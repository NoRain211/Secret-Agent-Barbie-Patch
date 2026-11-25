#include "cdaudio.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <SDL3/SDL.h>

#include "audio.h"
#include "avi.h"
#include "mci_defs.h"
#include "paths.h"
#include "sab/guest.h"
#include "sab_video_notify.h"
#include "video_int.h"

/* Keep roughly this much decoded audio queued in the SDL stream. */
#define CD_QUEUE_SECONDS 0.30
#define CD_READ_CHUNK 16384u

static uint64_t cd_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint32_t rd16(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* ── WAV parsing ───────────────────────────────────────────────────────── */
struct wav_info {
  uint32_t rate, channels, bits, block_align;
  uint32_t data_offset, data_bytes;
};

static bool parse_wav(const char* path, struct wav_info* info) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  uint8_t hdr[12];
  if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) != 0 ||
      memcmp(hdr + 8, "WAVE", 4) != 0) {
    fclose(f);
    return false;
  }
  bool have_fmt = false, have_data = false;
  memset(info, 0, sizeof(*info));
  for (int guard = 0; guard < 64 && !have_data; ++guard) {
    uint8_t ch[8];
    if (fread(ch, 1, 8, f) != 8) break;
    uint32_t size = rd32(ch + 4);
    if (memcmp(ch, "fmt ", 4) == 0) {
      uint8_t fmt[40];
      uint32_t want = size < sizeof(fmt) ? size : (uint32_t)sizeof(fmt);
      if (want < 16 || fread(fmt, 1, want, f) != want) break;
      if (size > want && fseek(f, (long)(size - want), SEEK_CUR) != 0) break;
      uint16_t tag = (uint16_t)rd16(fmt);
      if (tag == 0xFFFE && want >= 40) {
        /* WAVE_FORMAT_EXTENSIBLE: the first two bytes of the subformat GUID
         * are the actual format tag. */
        tag = (uint16_t)rd16(fmt + 24);
      }
      if (tag != 1) {
        fclose(f);
        return false;
      }
      info->channels = rd16(fmt + 2);
      info->rate = rd32(fmt + 4);
      info->block_align = rd16(fmt + 12);
      info->bits = rd16(fmt + 14);
      if (info->block_align == 0)
        info->block_align = (uint16_t)(info->channels * ((info->bits + 7) / 8));
      have_fmt = true;
      if (size & 1) fseek(f, 1, SEEK_CUR);
    } else if (memcmp(ch, "data", 4) == 0) {
      long pos = ftell(f);
      if (pos < 0) break;
      long end = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
      if (end < 0) break;
      info->data_offset = (uint32_t)pos;
      info->data_bytes = size;
      if ((long)size > end - pos || pos > end)
        info->data_bytes = (uint32_t)(end - pos);
      have_data = true;
      break;
    } else {
      if (fseek(f, (long)(size + (size & 1)), SEEK_CUR) != 0) break;
    }
  }
  fclose(f);
  if (!have_fmt || !have_data) return false;
  if (info->channels == 0 || info->channels > 2 || info->rate == 0 ||
      info->block_align == 0)
    return false;
  if (info->bits != 8 && info->bits != 16 && info->bits != 24 &&
      info->bits != 32)
    return false;
  /* Trim a partial frame. */
  info->data_bytes -= info->data_bytes % info->block_align;
  if (info->data_bytes == 0) return false;
  return true;
}

/* ── Track discovery ───────────────────────────────────────────────────── */
static bool parse_track_number(const char* name, uint32_t* number) {
  if (strncasecmp(name, "track", 5) != 0) return false;
  const char* p = name + 5;
  uint32_t n = 0;
  int digits = 0;
  while (*p >= '0' && *p <= '9' && digits < 3) {
    n = n * 10u + (uint32_t)(*p - '0');
    p++;
    digits++;
  }
  if (digits == 0) return false;
  if (strcasecmp(p, ".wav") != 0) return false;
  if (n == 0) return false;
  *number = n;
  return true;
}

static int cmp_track(const void* a, const void* b) {
  const struct cd_track* ta = a;
  const struct cd_track* tb = b;
  if (ta->number < tb->number) return -1;
  if (ta->number > tb->number) return 1;
  return 0;
}

static uint32_t scan_dir(const char* dir, struct cd_track* tracks,
                         uint32_t cap) {
  DIR* d = opendir(dir);
  if (!d) return 0;
  uint32_t count = 0;
  struct dirent* ent;
  while ((ent = readdir(d)) != NULL && count < cap) {
    uint32_t number = 0;
    if (!parse_track_number(ent->d_name, &number)) continue;
    if (number < 2) continue; /* track 1 is the data track */
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) >=
        (int)sizeof(path))
      continue;
    struct wav_info wi;
    if (!parse_wav(path, &wi)) continue;
    struct cd_track* t = &tracks[count];
    memset(t, 0, sizeof(*t));
    t->number = number;
    snprintf(t->path, sizeof(t->path), "%s", path);
    t->rate = wi.rate;
    t->channels = wi.channels;
    t->bits = wi.bits;
    t->block_align = wi.block_align;
    t->data_offset = wi.data_offset;
    t->data_bytes = wi.data_bytes;
    t->duration = (double)(wi.data_bytes / wi.block_align) / (double)wi.rate;
    count++;
  }
  closedir(d);
  if (count > 1) qsort(tracks, count, sizeof(*tracks), cmp_track);
  return count;
}

bool cd_audio_scan(struct video_device* dev) {
  if (!dev) return false;
  cd_audio_free(dev);
  const char* base = getenv("SAB_GAME_DIR");
  if (!base || !*base) base = ".";
  static const char* dirs[] = {"Music", "CDAudio"};
  struct cd_track* tracks = calloc(CD_MAX_TRACKS, sizeof(*tracks));
  if (!tracks) return false;
  uint32_t total = 0;
  for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
    char dir[4096];
    if (!video_find_subdir(base, dirs[i], dir, sizeof(dir))) continue;
    total = scan_dir(dir, tracks, CD_MAX_TRACKS);
    if (total) break;
  }
  if (total == 0) {
    free(tracks);
    dev->cd_media_present = false;
    return false;
  }
  dev->cd_tracks = tracks;
  dev->cd_track_count = total;
  dev->cd_media_present = true;
  dev->cd_total_seconds = 0.0;
  for (uint32_t i = 0; i < total; ++i) dev->cd_total_seconds += tracks[i].duration;
  dev->cd_current_track = tracks[0].number;
  dev->cd_position_seconds = 0.0;
  dev->cd_first_index = 0;
  dev->cd_last_index = total - 1;
  dev->cd_selected_seconds = 0.0;
  return true;
}

void cd_audio_free(struct video_device* dev) {
  if (!dev) return;
  if (dev->cd_feed) {
    cd_audio_stop(dev, false, 0);
  }
  if (dev->cd_stream) {
    SDL_DestroyAudioStream(dev->cd_stream);
    dev->cd_stream = NULL;
  }
  free(dev->cd_tracks);
  dev->cd_tracks = NULL;
  dev->cd_track_count = 0;
  dev->cd_media_present = false;
  dev->cd_total_seconds = 0.0;
  dev->cd_playing = false;
  dev->cd_finished = false;
  dev->cd_position_seconds = 0.0;
}

/* ── Feeder thread ─────────────────────────────────────────────────────── */
struct cd_feed_track {
  char path[4096];
  uint32_t data_offset;
  uint32_t start_byte, end_byte;
};

struct cd_feed {
  SDL_AudioStream* stream;
  SDL_Thread* thread;
  SDL_AtomicInt stop;
  SDL_AtomicInt done;
  uint32_t channels;
  uint32_t rate;
  uint32_t track_count;
  struct cd_feed_track tracks[CD_MAX_TRACKS];
};

static int SDLCALL cd_feed_thread(void* userdata) {
  struct cd_feed* f = userdata;
  avi_stream stream;
  memset(&stream, 0, sizeof(stream));
  stream.present = true;
  stream.format_tag = 1;
  stream.channels = (uint16_t)f->channels;
  stream.bits_per_sample = 16;
  stream.block_align = (uint16_t)(f->channels * 2);
  audio_decoder* dec = audio_create(&stream);
  uint8_t* buf = malloc(CD_READ_CHUNK);
  size_t queue_limit =
      (size_t)(CD_QUEUE_SECONDS * (double)f->rate * (double)f->channels * 2.0);
  for (uint32_t i = 0; i < f->track_count && dec && buf; ++i) {
    if (SDL_GetAtomicInt(&f->stop)) break;
    struct cd_feed_track* t = &f->tracks[i];
    FILE* fp = fopen(t->path, "rb");
    if (!fp) continue;
    if (fseek(fp, (long)(t->data_offset + t->start_byte), SEEK_SET) != 0) {
      fclose(fp);
      continue;
    }
    uint32_t remaining = t->end_byte > t->start_byte
                             ? t->end_byte - t->start_byte
                             : 0;
    while (remaining > 0 && !SDL_GetAtomicInt(&f->stop)) {
      uint32_t want = remaining < CD_READ_CHUNK ? remaining : CD_READ_CHUNK;
      uint32_t align = (uint32_t)f->channels * 2u;
      want -= want % align;
      if (want == 0) break;
      size_t got = fread(buf, 1, want, fp);
      got -= got % align;
      if (got == 0) break;
      const int16_t* pcm = NULL;
      uint32_t frames = audio_decode(dec, buf, (uint32_t)got, &pcm);
      if (frames && pcm)
        SDL_PutAudioStreamData(f->stream, pcm,
                               (int)((size_t)frames * f->channels * 2u));
      remaining -= (uint32_t)got;
      while (!SDL_GetAtomicInt(&f->stop) &&
             SDL_GetAudioStreamQueued(f->stream) > (int)queue_limit)
        SDL_Delay(5);
    }
    fclose(fp);
  }
  free(buf);
  audio_destroy(dec);
  SDL_SetAtomicInt(&f->done, 1);
  return 0;
}

/* ── Selection helper ──────────────────────────────────────────────────── */
static double tmsf_offset_seconds(uint32_t value) {
  uint32_t track = value & 0xFFu;
  (void)track;
  uint32_t minutes = (value >> 8) & 0xFFu;
  uint32_t seconds = (value >> 16) & 0xFFu;
  uint32_t frames = (value >> 24) & 0xFFu;
  return (double)minutes * 60.0 + (double)seconds + (double)frames / 75.0;
}

/* Resolves an MCI position to (track index, offset within track).  Returns
 * false when no track is at or after that position. */
static bool resolve_position(struct video_device* dev, uint32_t value,
                             bool is_time_value, uint32_t* index,
                             double* offset) {
  if (is_time_value) {
    double t = (double)value / 1000.0;
    double acc = 0.0;
    for (uint32_t i = 0; i < dev->cd_track_count; ++i) {
      if (t < acc + dev->cd_tracks[i].duration) {
        *index = i;
        *offset = t - acc;
        return true;
      }
      acc += dev->cd_tracks[i].duration;
    }
    *index = dev->cd_track_count - 1;
    *offset = dev->cd_tracks[*index].duration;
    return true;
  }
  uint32_t track = value & 0xFFu;
  double off = tmsf_offset_seconds(value);
  if (track == 0) {
    *index = 0;
    *offset = 0.0;
    return true;
  }
  for (uint32_t i = 0; i < dev->cd_track_count; ++i) {
    if (dev->cd_tracks[i].number == track) {
      *index = i;
      *offset = off;
      return true;
    }
  }
  for (uint32_t i = 0; i < dev->cd_track_count; ++i) {
    if (dev->cd_tracks[i].number > track) {
      *index = i;
      *offset = 0.0;
      return true;
    }
  }
  return false;
}

static double track_start_seconds(const struct video_device* dev,
                                  uint32_t index) {
  double acc = 0.0;
  for (uint32_t i = 0; i < index && i < dev->cd_track_count; ++i)
    acc += dev->cd_tracks[i].duration;
  return acc;
}

/* ── Playback ──────────────────────────────────────────────────────────── */
static void feed_close(struct video_device* dev) {
  if (!dev->cd_feed) return;
  struct cd_feed* f = dev->cd_feed;
  SDL_SetAtomicInt(&f->stop, 1);
  /* The thread may be sleeping in SDL_Delay(5); wait for it before freeing
   * anything it reads. */
  if (f->thread) SDL_WaitThread(f->thread, NULL);
  if (dev->cd_stream) {
    SDL_DestroyAudioStream(dev->cd_stream);
    dev->cd_stream = NULL;
  }
  free(f);
  dev->cd_feed = NULL;
  dev->cd_playing = false;
  dev->cd_finished = false;
}

uint32_t cd_audio_play(struct video_device* dev, uint32_t from, uint32_t to,
                       bool has_from, bool has_to, bool notify,
                       uint32_t notify_hwnd) {
  if (!dev || !dev->cd_audio) return MCIERR_INVALID_DEVICE_ID;
  if (!dev->cd_media_present) return MCIERR_HARDWARE;

  uint32_t first = 0, last = dev->cd_track_count - 1;
  double start_off = 0.0;
  double end_off = dev->cd_tracks[last].duration;
  bool is_time = dev->time_format == MCI_FORMAT_MILLISECONDS;
  if (has_from) {
    if (!resolve_position(dev, from, is_time, &first, &start_off))
      return MCIERR_OUTOFRANGE;
  }
  if (has_to) {
    if (!resolve_position(dev, to, is_time, &last, &end_off))
      return MCIERR_OUTOFRANGE;
  }
  if (last < first) last = first;
  if (end_off <= 0.0) end_off = dev->cd_tracks[last].duration;
  if (start_off < 0.0) start_off = 0.0;
  if (start_off > dev->cd_tracks[first].duration)
    start_off = dev->cd_tracks[first].duration;

  /* Tear down any previous selection first (without a notification). */
  feed_close(dev);

  struct cd_feed* f = calloc(1, sizeof(*f));
  if (!f) return MCIERR_OUT_OF_MEMORY;
  f->channels = dev->cd_tracks[first].channels;
  f->rate = dev->cd_tracks[first].rate;
  f->track_count = last - first + 1;
  for (uint32_t i = first, n = 0; i <= last; ++i, ++n) {
    struct cd_feed_track* ft = &f->tracks[n];
    const struct cd_track* t = &dev->cd_tracks[i];
    snprintf(ft->path, sizeof(ft->path), "%s", t->path);
    ft->data_offset = t->data_offset;
    uint32_t bytes_per_second = t->rate * t->block_align;
    ft->start_byte = 0;
    ft->end_byte = t->data_bytes;
    if (i == first && start_off > 0.0) {
      double b = start_off * (double)bytes_per_second;
      ft->start_byte = (uint32_t)b;
      ft->start_byte -= ft->start_byte % t->block_align;
    }
    if (i == last) {
      double b = end_off * (double)bytes_per_second;
      uint32_t end = (uint32_t)b;
      end -= end % t->block_align;
      if (end < t->data_bytes) ft->end_byte = end;
    }
    if (ft->start_byte > ft->end_byte) ft->start_byte = ft->end_byte;
  }

  if (SDL_WasInit(SDL_INIT_AUDIO) == 0) SDL_InitSubSystem(SDL_INIT_AUDIO);
  SDL_AudioSpec spec;
  SDL_zero(spec);
  spec.format = SDL_AUDIO_S16;
  spec.channels = (int)dev->cd_tracks[first].channels;
  spec.freq = (int)dev->cd_tracks[first].rate;
  SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
  if (!stream) {
    free(f);
    sab_log("cdaudio: cannot open SDL audio stream: %s", SDL_GetError());
    return MCIERR_HARDWARE;
  }
  f->stream = stream;
  dev->cd_feed = f;
  dev->cd_stream = stream;
  f->thread = SDL_CreateThread(cd_feed_thread, "sab-cd-audio", f);
  if (!f->thread) {
    SDL_DestroyAudioStream(stream);
    dev->cd_stream = NULL;
    free(f);
    dev->cd_feed = NULL;
    return MCIERR_HARDWARE;
  }
  SDL_ResumeAudioStreamDevice(stream);

  dev->cd_first_index = first;
  dev->cd_last_index = last;
  dev->cd_start_offset = start_off;
  dev->cd_end_offset = end_off;
  dev->cd_selected_seconds = 0.0;
  for (uint32_t i = first; i <= last; ++i) {
    double d = dev->cd_tracks[i].duration;
    if (i == first) d -= start_off;
    if (i == last) d -= (dev->cd_tracks[i].duration - end_off);
    if (d > 0.0) dev->cd_selected_seconds += d;
  }
  dev->cd_position_seconds = track_start_seconds(dev, first) + start_off;
  dev->cd_current_track = dev->cd_tracks[first].number;
  dev->cd_playing = true;
  dev->cd_finished = false;
  dev->cd_start_ns = cd_now_ns();
  dev->notify = notify;
  dev->notify_hwnd = notify_hwnd;
  dev->state = VIDEO_PLAYING;
  return 0;
}

uint32_t cd_audio_stop(struct video_device* dev, bool notify,
                       uint32_t notify_hwnd) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  if (dev->state == VIDEO_PLAYING) {
    double elapsed = (double)(cd_now_ns() - dev->cd_start_ns) / 1e9;
    dev->cd_position_seconds += elapsed;
    if (dev->cd_position_seconds >
        track_start_seconds(dev, dev->cd_track_count))
      dev->cd_position_seconds = dev->cd_total_seconds;
  }
  feed_close(dev);
  dev->state = VIDEO_STOPPED;
  if (notify && notify_hwnd) {
    sab_post_guest_message(notify_hwnd, SAB_MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL,
                           dev->id);
  }
  dev->notify = false;
  dev->notify_hwnd = 0;
  return 0;
}

uint32_t cd_audio_pause(struct video_device* dev) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  if (dev->state == VIDEO_PLAYING) {
    double elapsed = (double)(cd_now_ns() - dev->cd_start_ns) / 1e9;
    dev->cd_position_seconds += elapsed;
    dev->state = VIDEO_PAUSED;
    if (dev->cd_stream) SDL_PauseAudioStreamDevice(dev->cd_stream);
  }
  return 0;
}

uint32_t cd_audio_resume(struct video_device* dev) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  if (dev->state == VIDEO_PAUSED) {
    dev->state = VIDEO_PLAYING;
    dev->cd_start_ns = cd_now_ns();
    if (dev->cd_stream) SDL_ResumeAudioStreamDevice(dev->cd_stream);
  }
  return 0;
}

void cd_audio_tick(struct video_device* dev) {
  if (!dev || !dev->cd_playing || dev->state == VIDEO_PAUSED) return;
  struct cd_feed* f = dev->cd_feed;
  if (!f) return;
  double elapsed = (double)(cd_now_ns() - dev->cd_start_ns) / 1e9;
  bool queued_empty =
      dev->cd_stream && SDL_GetAudioStreamQueued(dev->cd_stream) == 0;
  bool all_queued = SDL_GetAtomicInt(&f->done) != 0;
  bool time_up = elapsed >= dev->cd_selected_seconds + 0.75;
  if ((all_queued && queued_empty) || time_up) {
    dev->cd_position_seconds += elapsed;
    if (dev->cd_position_seconds > dev->cd_total_seconds)
      dev->cd_position_seconds = dev->cd_total_seconds;
    dev->state = VIDEO_STOPPED;
    bool notify = dev->notify;
    uint32_t hwnd = dev->notify_hwnd;
    feed_close(dev);
    dev->notify = false;
    dev->notify_hwnd = 0;
    if (notify && hwnd) {
      sab_post_guest_message(hwnd, SAB_MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL,
                             dev->id);
    }
  }
}

/* ── Status ────────────────────────────────────────────────────────────── */
static double current_position_seconds(struct video_device* dev) {
  double pos = dev->cd_position_seconds;
  if (dev->state == VIDEO_PLAYING)
    pos += (double)(cd_now_ns() - dev->cd_start_ns) / 1e9;
  if (pos > dev->cd_total_seconds) pos = dev->cd_total_seconds;
  if (pos < 0.0) pos = 0.0;
  return pos;
}

uint32_t cd_audio_length_ms(const struct video_device* dev) {
  if (!dev || !dev->cd_media_present) return 0;
  return (uint32_t)(dev->cd_total_seconds * 1000.0 + 0.5);
}

uint32_t cd_audio_position_ms(struct video_device* dev) {
  if (!dev || !dev->cd_media_present) return 0;
  return (uint32_t)(current_position_seconds(dev) * 1000.0 + 0.5);
}

uint32_t cd_audio_current_track(struct video_device* dev) {
  if (!dev || !dev->cd_media_present) return 0;
  double pos = current_position_seconds(dev);
  double acc = 0.0;
  for (uint32_t i = 0; i < dev->cd_track_count; ++i) {
    acc += dev->cd_tracks[i].duration;
    if (pos < acc) return dev->cd_tracks[i].number;
  }
  return dev->cd_tracks[dev->cd_track_count - 1].number;
}

uint32_t cd_audio_track_count(const struct video_device* dev) {
  return dev && dev->cd_media_present ? dev->cd_track_count : 0;
}
