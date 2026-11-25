#include "video_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "mci_defs.h"
#include "sab/gfx.h"
#include "sab_video_notify.h"

static struct video_device g_devices[VIDEO_MAX_DEVICES];

/* ── Weak integration hooks ──────────────────────────────────────────────
 * The real implementations arrive from user32/ddraw when the whole runtime
 * is linked.  The defaults keep sab_video buildable and testable alone. */
__attribute__((weak)) void sab_pump_events(void) {}

__attribute__((weak)) void sab_gfx_present_rgba(const void* pixels,
                                               uint32_t width, uint32_t height,
                                               uint32_t pitch) {
  (void)pixels;
  (void)width;
  (void)height;
  (void)pitch;
}

/* ── MM_MCINOTIFY fallback queue ───────────────────────────────────────── */
#define NOTIFY_QUEUE_SIZE 64
struct notify_entry {
  uint32_t hwnd, wparam, lparam;
};
static struct notify_entry g_notify[NOTIFY_QUEUE_SIZE];
static unsigned g_notify_head, g_notify_tail;

__attribute__((weak)) void sab_post_guest_message(uint32_t hwnd, uint32_t msg,
                                                  uint32_t wparam,
                                                  uint32_t lparam) {
  if (msg != SAB_MM_MCINOTIFY) return;
  unsigned next = (g_notify_head + 1) % NOTIFY_QUEUE_SIZE;
  if (next == g_notify_tail) g_notify_tail = (g_notify_tail + 1) % NOTIFY_QUEUE_SIZE;
  g_notify[g_notify_head] = (struct notify_entry){hwnd, wparam, lparam};
  g_notify_head = next;
}

int sab_video_take_notify(uint32_t* hwnd, uint32_t* wparam, uint32_t* lparam) {
  if (g_notify_tail == g_notify_head) return 0;
  struct notify_entry e = g_notify[g_notify_tail];
  g_notify_tail = (g_notify_tail + 1) % NOTIFY_QUEUE_SIZE;
  if (hwnd) *hwnd = e.hwnd;
  if (wparam) *wparam = e.wparam;
  if (lparam) *lparam = e.lparam;
  return 1;
}

static void post_notify(const struct video_device* dev, uint32_t status) {
  if (!dev->notify || !dev->notify_hwnd) return;
  sab_post_guest_message(dev->notify_hwnd, SAB_MM_MCINOTIFY, status, dev->id);
}

/* ── Time helpers ──────────────────────────────────────────────────────── */
static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_ns(uint64_t ns) {
  struct timespec ts;
  ts.tv_sec = (time_t)(ns / 1000000000ull);
  ts.tv_nsec = (long)(ns % 1000000000ull);
  nanosleep(&ts, NULL);
}

double video_device_frame_period(const struct video_device* dev) {
  if (!dev || !dev->avi_open) return 1.0 / 15.0;
  if (dev->avi.video.rate && dev->avi.video.scale)
    return (double)dev->avi.video.scale / (double)dev->avi.video.rate;
  if (dev->avi.usec_per_frame) return (double)dev->avi.usec_per_frame / 1e6;
  return dev->duration > 0.0 && dev->frame_count
             ? dev->duration / (double)dev->frame_count
             : 1.0 / 15.0;
}

uint32_t video_device_length_frames(const struct video_device* dev) {
  return dev ? dev->frame_count : 0;
}

double video_device_position_seconds(struct video_device* dev) {
  if (!dev || !dev->avi_open) return 0.0;
  if (dev->state == VIDEO_PLAYING &&
      dev->avi.video.rate && dev->avi.video.scale) {
    double elapsed = (double)(now_ns() - dev->play_start_ns) / 1e9;
    double t = (double)dev->play_start_frame * video_device_frame_period(dev) +
               elapsed;
    if (t > dev->duration) t = dev->duration;
    return t;
  }
  return (double)dev->frame * video_device_frame_period(dev);
}

uint32_t video_device_position_frames(struct video_device* dev) {
  if (!dev) return 0;
  if (dev->state == VIDEO_PLAYING && dev->avi_open) {
    double t = video_device_position_seconds(dev);
    uint32_t f = avi_frame_at_time(&dev->avi, t);
    if (f >= dev->frame_count) f = dev->frame_count ? dev->frame_count - 1 : 0;
    return f;
  }
  return dev->frame;
}

/* ── Device lifetime ───────────────────────────────────────────────────── */
struct video_device* video_device_alloc(void) {
  for (int i = 0; i < VIDEO_MAX_DEVICES; ++i) {
    if (!g_devices[i].used) {
      memset(&g_devices[i], 0, sizeof(g_devices[i]));
      g_devices[i].used = true;
      g_devices[i].id = (uint32_t)i + 1;
      g_devices[i].decoded_frame = UINT32_MAX;
      g_devices[i].time_format = MCI_FORMAT_MILLISECONDS;
      return &g_devices[i];
    }
  }
  return NULL;
}

static void close_audio(struct video_device* dev) {
  if (dev->stream) {
    SDL_DestroyAudioStream(dev->stream);
    dev->stream = NULL;
  }
}

static void free_contents(struct video_device* dev) {
  close_audio(dev);
  audio_destroy(dev->audio);
  dev->audio = NULL;
  if (dev->cinepak) {
    cinepak_destroy(dev->cinepak);
    dev->cinepak = NULL;
    dev->rgba = NULL;
  } else {
    free(dev->rgba);
    dev->rgba = NULL;
  }
  if (dev->avi_open) avi_close(&dev->avi);
  dev->avi_open = false;
  dev->cd_audio = false;
  dev->frame_count = 0;
  dev->duration = 0.0;
  dev->frame = 0;
  dev->decoded_frame = UINT32_MAX;
  dev->have_frame = false;
  dev->state = VIDEO_STOPPED;
  dev->notify = false;
  dev->notify_hwnd = 0;
  dev->audio_chunk = 0;
}

void video_device_release(struct video_device* dev) {
  if (!dev) return;
  free_contents(dev);
  dev->used = false;
}

struct video_device* video_device_lookup(uint32_t id) {
  if (id == 0 || id > VIDEO_MAX_DEVICES) return NULL;
  struct video_device* dev = &g_devices[id - 1];
  return dev->used ? dev : NULL;
}

/* ── Decoding ──────────────────────────────────────────────────────────── */
static uint8_t mask_channel(uint32_t v, uint32_t mask) {
  if (!mask) return 0;
  int shift = 0;
  while (!(mask & 1u)) {
    mask >>= 1;
    shift++;
    if (shift > 31) return 0;
  }
  int bits = 0;
  uint32_t m = mask;
  while (m & 1u) {
    bits++;
    m >>= 1;
  }
  uint32_t value = (v >> shift) & ((1u << bits) - 1u);
  if (bits == 0) return 0;
  return (uint8_t)((value * 255u) / ((1u << bits) - 1u));
}

static uint8_t scale5(uint32_t v) {
  return (uint8_t)((v * 255u) / 31u);
}

static bool decode_dib(struct video_device* dev, const uint8_t* data,
                       uint32_t size) {
  const avi_stream* v = &dev->avi.video;
  uint32_t bpp = v->bit_count;
  if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return false;
  uint64_t stride64 = ((uint64_t)v->width * bpp + 31u) / 32u * 4u;
  if (stride64 == 0 || stride64 > 0xFFFFFFFFu) return false;
  uint32_t stride = (uint32_t)stride64;
  uint32_t rows = v->height;
  if ((uint64_t)stride * rows > size) {
    rows = (uint32_t)(size / stride);
    if (rows == 0) return false;
  }
  uint8_t* out = dev->rgba;
  for (uint32_t y = 0; y < v->height; ++y) {
    uint32_t sy = v->top_down ? y : (v->height - 1u - y);
    if (sy >= rows) {
      memset(out + (size_t)y * v->width * 4, 0, (size_t)v->width * 4);
      for (uint32_t x = 0; x < v->width; ++x)
        out[((size_t)y * v->width + x) * 4 + 3] = 255;
      continue;
    }
    const uint8_t* src = data + (size_t)sy * stride;
    for (uint32_t x = 0; x < v->width; ++x) {
      uint8_t r = 0, g = 0, b = 0;
      if (bpp == 8) {
        uint8_t idx = src[x];
        uint32_t entry = idx < v->palette_count ? v->palette[idx] : 0;
        r = (uint8_t)(entry >> 16);
        g = (uint8_t)(entry >> 8);
        b = (uint8_t)entry;
      } else if (bpp == 16) {
        uint32_t px = (uint32_t)src[2 * x] | ((uint32_t)src[2 * x + 1] << 8);
        if (v->compression == 3 && (v->red_mask | v->green_mask | v->blue_mask))
          r = mask_channel(px, v->red_mask),
          g = mask_channel(px, v->green_mask),
          b = mask_channel(px, v->blue_mask);
        else
          r = scale5((px >> 10) & 31u), g = scale5((px >> 5) & 31u),
          b = scale5(px & 31u);
      } else if (bpp == 24) {
        const uint8_t* p = src + 3 * x;
        b = p[0];
        g = p[1];
        r = p[2];
      } else {
        const uint8_t* p = src + 4 * x;
        if (v->compression == 3 && (v->red_mask | v->green_mask | v->blue_mask)) {
          uint32_t px = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
          r = mask_channel(px, v->red_mask);
          g = mask_channel(px, v->green_mask);
          b = mask_channel(px, v->blue_mask);
        } else {
          b = p[0];
          g = p[1];
          r = p[2];
        }
      }
      size_t o = ((size_t)y * v->width + x) * 4;
      out[o + 0] = r;
      out[o + 1] = g;
      out[o + 2] = b;
      out[o + 3] = 255;
    }
  }
  return true;
}

static bool decode_one(struct video_device* dev, uint32_t index) {
  uint32_t size = 0;
  const uint8_t* data = avi_frame_data(&dev->avi, index, &size);
  if (!data || size == 0) return dev->have_frame;
  bool ok;
  if (dev->cinepak)
    ok = cinepak_decode_frame(dev->cinepak, data, size);
  else
    ok = decode_dib(dev, data, size);
  if (ok) dev->have_frame = true;
  return ok;
}

static void ensure_decoded(struct video_device* dev, uint32_t target) {
  if (!dev->avi_open || dev->frame_count == 0) return;
  if (target >= dev->frame_count) target = dev->frame_count - 1;
  if (dev->decoded_frame != UINT32_MAX && dev->decoded_frame == target) return;
  if (dev->decoded_frame == UINT32_MAX || target < dev->decoded_frame) {
    if (dev->cinepak) cinepak_reset(dev->cinepak);
    dev->decoded_frame = UINT32_MAX;
    dev->have_frame = false;
    for (uint32_t f = 0; f <= target; ++f) decode_one(dev, f);
  } else {
    for (uint32_t f = dev->decoded_frame + 1; f <= target; ++f)
      decode_one(dev, f);
  }
  dev->decoded_frame = target;
}

static void present_frame(struct video_device* dev) {
  if (!dev->rgba || !dev->have_frame) return;
  sab_gfx_present_rgba(dev->rgba, dev->width, dev->height, dev->width * 4);
}

/* ── Audio ─────────────────────────────────────────────────────────────── */
static bool open_audio(struct video_device* dev) {
  if (dev->stream) return true;
  if (!dev->audio) return false;
  if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
  }
  SDL_AudioSpec spec;
  SDL_zero(spec);
  spec.format = SDL_AUDIO_S16;
  spec.channels = (int)audio_channels(dev->audio);
  spec.freq = (int)audio_rate(dev->audio);
  dev->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                          &spec, NULL, NULL);
  if (!dev->stream) return false;
  SDL_ResumeAudioStreamDevice(dev->stream);
  return true;
}

static void audio_seek(struct video_device* dev, double t) {
  close_audio(dev);
  dev->audio_chunk = 0;
  if (!dev->audio || dev->avi.audio_chunk_count == 0) return;
  for (uint32_t i = 0; i < dev->avi.audio_chunk_count; ++i) {
    double start =
        (double)avi_audio_start_sample(&dev->avi, i) / audio_rate(dev->audio);
    if (start + 0.5 >= t) {
      dev->audio_chunk = i;
      break;
    }
  }
}

static void feed_audio(struct video_device* dev, double t, double end_t) {
  if (!dev->stream || !dev->audio) return;
  uint32_t channels = audio_channels(dev->audio);
  uint32_t rate = audio_rate(dev->audio);
  if (channels == 0 || rate == 0) return;
  while (dev->audio_chunk < dev->avi.audio_chunk_count) {
    uint32_t size = 0;
    const uint8_t* data =
        avi_audio_data(&dev->avi, dev->audio_chunk, &size);
    double start =
        (double)avi_audio_start_sample(&dev->avi, dev->audio_chunk) / rate;
    if (!data || size == 0) {
      dev->audio_chunk++;
      continue;
    }
    const int16_t* pcm = NULL;
    uint32_t frames = audio_decode(dev->audio, data, size, &pcm);
    if (frames == 0 || !pcm) {
      dev->audio_chunk++;
      continue;
    }
    double duration = (double)frames / (double)rate;
    double end = start + duration;
    if (start > t + 0.20) break;
    if (start > end_t) break;
    uint32_t push = frames;
    if (end > end_t)
      push = (uint32_t)((end_t - start) * (double)rate);
    if (push > frames) push = frames;
    if (push && end >= t - 0.30) {
      SDL_PutAudioStreamData(dev->stream, pcm,
                             (int)((size_t)push * channels *
                                   sizeof(int16_t)));
    }
    dev->audio_chunk++;
    if (end > t + 0.75) break;
  }
}

/* ── Playback ──────────────────────────────────────────────────────────── */
static bool abort_requested(struct video_device* dev) {
  if (SDL_WasInit(SDL_INIT_VIDEO) == 0) return false;
  const bool* keys = SDL_GetKeyboardState(NULL);
  if (keys && (keys[SDL_SCANCODE_ESCAPE] || keys[SDL_SCANCODE_SPACE] ||
               keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER]))
    return true;
  SDL_MouseButtonFlags buttons = SDL_GetMouseState(NULL, NULL);
  return (buttons & ~dev->abort_mouse_mask) != 0;
}

static bool wait_until(struct video_device* dev, uint64_t deadline) {
  for (;;) {
    sab_pump_events();
    if (abort_requested(dev)) return false;
    uint64_t now = now_ns();
    if (now >= deadline) return true;
    uint64_t left = deadline - now;
    sleep_ns(left < 5000000ull ? left : 5000000ull);
  }
}

uint32_t video_device_play(struct video_device* dev, uint32_t from,
                           uint32_t to, bool wait, bool notify,
                           uint32_t notify_hwnd) {
  if (!dev || !dev->used) return MCIERR_INVALID_DEVICE_ID;
  dev->notify = notify;
  dev->notify_hwnd = notify_hwnd;
  if (dev->cd_audio) {
    dev->state = VIDEO_PLAYING;
    dev->play_start_ns = now_ns();
    dev->play_start_frame = 0;
    dev->end_frame = 0;
    return 0;
  }
  if (!dev->avi_open) return MCIERR_DEVICE_NOT_READY;
  if (dev->frame_count == 0) return MCIERR_DEVICE_NOT_READY;
  if (from >= dev->frame_count) from = dev->frame_count - 1;
  if (to == 0 || to > dev->frame_count) to = dev->frame_count;
  if (to <= from) {
    dev->state = VIDEO_STOPPED;
    return 0;
  }

  ensure_decoded(dev, from);
  present_frame(dev);
  dev->frame = from;
  dev->state = VIDEO_PLAYING;
  dev->play_start_frame = from;
  dev->play_start_ns = now_ns();
  dev->end_frame = to;
  dev->abort_mouse_mask =
      SDL_WasInit(SDL_INIT_VIDEO) ? SDL_GetMouseState(NULL, NULL) : 0;
  audio_seek(dev, avi_frame_time(&dev->avi, from));
  if (dev->audio) {
    open_audio(dev);
    feed_audio(dev, avi_frame_time(&dev->avi, from),
               avi_frame_time(&dev->avi, to));
  }

  if (!wait) return 0;

  double period = video_device_frame_period(dev);
  uint64_t start = dev->play_start_ns;
  bool aborted = false;
  uint32_t f = from;
  for (; f < to; ++f) {
    uint64_t deadline =
        start + (uint64_t)((double)(f - from) * period * 1e9);
    if (!wait_until(dev, deadline)) {
      aborted = true;
      break;
    }
    if (f != dev->frame || !dev->have_frame) {
      ensure_decoded(dev, f);
      present_frame(dev);
      dev->frame = f;
    }
    feed_audio(dev, avi_frame_time(&dev->avi, f + 1),
               avi_frame_time(&dev->avi, to));
  }
  if (!aborted) {
    dev->frame = to;
  } else {
    dev->frame = f;
  }
  dev->state = VIDEO_STOPPED;
  close_audio(dev);
  post_notify(dev, aborted ? MCI_NOTIFY_ABORTED : MCI_NOTIFY_SUCCESSFUL);
  dev->notify = false;
  return 0;
}

void video_device_advance(struct video_device* dev) {
  if (!dev || !dev->used || dev->state != VIDEO_PLAYING || dev->cd_audio)
    return;
  if (!dev->avi_open || dev->frame_count == 0) {
    dev->state = VIDEO_STOPPED;
    return;
  }
  double start_time = avi_frame_time(&dev->avi, dev->play_start_frame);
  double elapsed = (double)(now_ns() - dev->play_start_ns) / 1e9;
  double t = start_time + elapsed;
  double end_time = avi_frame_time(&dev->avi, dev->end_frame);
  uint32_t target = avi_frame_at_time(&dev->avi, t);
  if (target >= dev->end_frame) target = dev->end_frame - 1;
  if (target != dev->frame || !dev->have_frame) {
    ensure_decoded(dev, target);
    present_frame(dev);
    dev->frame = target;
  }
  feed_audio(dev, t, end_time);
  if (t >= end_time) {
    dev->frame = dev->end_frame;
    dev->state = VIDEO_STOPPED;
    close_audio(dev);
    post_notify(dev, MCI_NOTIFY_SUCCESSFUL);
    dev->notify = false;
  }
}

uint32_t video_device_stop(struct video_device* dev, bool notify,
                           uint32_t notify_hwnd) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  dev->notify = notify;
  dev->notify_hwnd = notify_hwnd;
  if (dev->state == VIDEO_PLAYING) {
    video_device_advance(dev);
    if (dev->state == VIDEO_STOPPED) {
      /* Advance reached the end and already notified. */
      dev->notify = false;
      return 0;
    }
  }
  dev->state = VIDEO_STOPPED;
  close_audio(dev);
  if (notify) post_notify(dev, MCI_NOTIFY_SUCCESSFUL);
  dev->notify = false;
  return 0;
}

uint32_t video_device_pause(struct video_device* dev) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  if (dev->state == VIDEO_PLAYING) {
    video_device_advance(dev);
    dev->state = VIDEO_PAUSED;
    if (dev->stream) SDL_PauseAudioStreamDevice(dev->stream);
  }
  return 0;
}

uint32_t video_device_resume(struct video_device* dev) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  if (dev->state == VIDEO_PAUSED) {
    dev->play_start_frame = dev->frame;
    dev->play_start_ns = now_ns();
    dev->state = VIDEO_PLAYING;
    if (dev->stream) SDL_ResumeAudioStreamDevice(dev->stream);
  }
  return 0;
}

uint32_t video_device_seek(struct video_device* dev, uint32_t frame) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  if (!dev->avi_open) return MCIERR_DEVICE_NOT_READY;
  if (dev->state == VIDEO_PLAYING) video_device_advance(dev);
  close_audio(dev);
  dev->state = VIDEO_STOPPED;
  if (frame >= dev->frame_count) frame = dev->frame_count - 1;
  ensure_decoded(dev, frame);
  present_frame(dev);
  dev->frame = frame;
  audio_seek(dev, avi_frame_time(&dev->avi, frame));
  return 0;
}

uint32_t video_device_seek_units(struct video_device* dev, uint32_t units,
                                 bool from_end) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  uint32_t target;
  if (from_end) {
    target = dev->frame_count ? dev->frame_count - 1 : 0;
  } else if (dev->time_format == MCI_FORMAT_FRAMES) {
    target = units;
  } else {
    target = avi_frame_at_time(&dev->avi, (double)units / 1000.0);
  }
  return video_device_seek(dev, target);
}

/* ── Opening ───────────────────────────────────────────────────────────── */
uint32_t video_device_open(struct video_device* dev, const char* path,
                           const char* type, const char* alias,
                           uint32_t parent_hwnd) {
  if (!dev || !dev->used) return MCIERR_INVALID_DEVICE_ID;
  free_contents(dev);
  if (type) {
    while (*type == ' ' || *type == '\t') type++;
  }
  bool cd = type && strcasecmp(type, "cdaudio") == 0;
  bool avi = !type || !*type || strcasecmp(type, "avivideo") == 0;
  if (!cd && !avi) return MCIERR_DEVICE_NOT_INSTALLED;
  if (alias) {
    snprintf(dev->alias, sizeof(dev->alias), "%s", alias);
  } else {
    dev->alias[0] = 0;
  }
  if (path && *path) {
    snprintf(dev->element, sizeof(dev->element), "%s", path);
  } else {
    dev->element[0] = 0;
  }
  if (cd) {
    dev->cd_audio = true;
    dev->hwnd = parent_hwnd;
    dev->duration = 0.0;
    return 0;
  }
  dev->cd_audio = false;
  dev->hwnd = parent_hwnd;
  if (!path || !*path) return MCIERR_FILENAME_REQUIRED;
  if (!avi_open(&dev->avi, path)) return MCIERR_FILE_NOT_FOUND;
  dev->avi_open = true;
  if (!avi_video_supported(&dev->avi)) {
    free_contents(dev);
    return MCIERR_UNSUPPORTED_FUNCTION;
  }
  dev->width = dev->avi.video.width;
  dev->height = dev->avi.video.height;
  dev->frame_count = dev->avi.frame_count;
  dev->duration = (double)dev->avi.frame_count *
                  (dev->avi.video.rate && dev->avi.video.scale
                       ? (double)dev->avi.video.scale /
                             (double)dev->avi.video.rate
                       : (dev->avi.usec_per_frame
                              ? (double)dev->avi.usec_per_frame / 1e6
                              : 1.0 / 15.0));
  dev->frame = 0;
  dev->decoded_frame = UINT32_MAX;
  dev->have_frame = false;
  dev->state = VIDEO_STOPPED;
  if (dev->avi.video.compression == ('c' | ('v' << 8) | ('i' << 16) |
                                     ((uint32_t)'d' << 24))) {
    dev->cinepak = cinepak_create(dev->width, dev->height);
    if (!dev->cinepak) {
      free_contents(dev);
      return MCIERR_OUT_OF_MEMORY;
    }
    dev->rgba = cinepak_rgba(dev->cinepak);
  } else {
    dev->rgba = malloc((size_t)dev->width * dev->height * 4);
    if (!dev->rgba) {
      free_contents(dev);
      return MCIERR_OUT_OF_MEMORY;
    }
    memset(dev->rgba, 0, (size_t)dev->width * dev->height * 4);
    for (size_t i = 0; i < (size_t)dev->width * dev->height; ++i)
      dev->rgba[i * 4 + 3] = 255;
  }
  if (dev->avi.audio.present && audio_supported(&dev->avi.audio)) {
    dev->audio = audio_create(&dev->avi.audio);
  }
  return 0;
}

uint32_t video_device_close(struct video_device* dev) {
  if (!dev) return MCIERR_INVALID_DEVICE_ID;
  free_contents(dev);
  return 0;
}
