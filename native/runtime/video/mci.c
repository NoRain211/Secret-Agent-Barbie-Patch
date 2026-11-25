/* WINMM mciSendCommandA for the game's cutscene player and CD music.
 *
 * The AVI player is exposed as the "avivideo" MCI device.  The "cdaudio"
 * device plays ripped PCM WAV tracks from SAB_GAME_DIR (see cdaudio.c) and
 * reports no media when the disc images are absent.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "cdaudio.h"
#include "mci_defs.h"
#include "paths.h"
#include "sab/guest.h"
#include "sab/gfx.h"
#include "sab_video_notify.h"
#include "video_int.h"

#define MCI_ALL_DEVICE_ID 0xFFFFFFFFu

/* Device slots live in playback.c; ids are 1-based slot indices. */

/* ── Time conversion ───────────────────────────────────────────────────── */
static double frame_to_ms(const struct video_device* dev, double frames) {
  double period = video_device_frame_period(dev);
  return frames * period * 1000.0;
}

static uint32_t units_to_frame(struct video_device* dev, uint32_t units) {
  if (dev->time_format == MCI_FORMAT_FRAMES) return units;
  double seconds = (double)units / 1000.0;
  uint32_t frames = (uint32_t)(seconds / video_device_frame_period(dev) + 0.5);
  uint32_t length = video_device_length_frames(dev);
  if (length == 0) return 0;
  if (frames >= length) return length;
  return frames;
}

static uint32_t frame_to_units(struct video_device* dev, uint32_t frames) {
  if (dev->time_format == MCI_FORMAT_FRAMES) return frames;
  double ms = frame_to_ms(dev, (double)frames);
  if (ms < 0) return 0;
  if (ms > 4294967295.0) return 0xFFFFFFFFu;
  return (uint32_t)(ms + 0.5);
}

/* ── Commands ──────────────────────────────────────────────────────────── */
static uint32_t do_open(uint32_t flags, uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  uint32_t callback = sab_rd32(params + 0);
  char type[512] = {0};
  char element[2048] = {0};
  char alias[128] = {0};
  uint32_t parent = 0;

  if (flags & MCI_OPEN_TYPE_ID) {
    uint32_t id = sab_rd32(params + 8) & 0xFFFFu;
    if (id == MCI_DEVTYPE_ANIMATION)
      snprintf(type, sizeof(type), "avivideo");
    else if (id == MCI_DEVTYPE_CD_AUDIO)
      snprintf(type, sizeof(type), "cdaudio");
    else {
      snprintf(type, sizeof(type), "%u", id);
    }
  } else if (flags & MCI_OPEN_TYPE) {
    video_guest_string(sab_rd32(params + 8), type, sizeof(type));
  }
  if (flags & MCI_OPEN_ELEMENT) {
    video_guest_string(sab_rd32(params + 12), element, sizeof(element));
  }
  if (flags & MCI_OPEN_ALIAS) {
    video_guest_string(sab_rd32(params + 16), alias, sizeof(alias));
  }
  if (flags & (MCI_ANIM_OPEN_WS | MCI_ANIM_OPEN_PARENT)) {
    parent = sab_rd32(params + 24);
  }

  struct video_device* dev = video_device_alloc();
  if (!dev) return MCIERR_OUT_OF_MEMORY;

  bool cd_type = type[0] && strcasecmp(type, "cdaudio") == 0;
  char host_path[4096];
  bool have_path = !cd_type && element[0] &&
                   video_resolve_path(element, host_path, sizeof(host_path));
  uint32_t err;
  if (!cd_type && element[0] && !have_path) {
    err = MCIERR_FILE_NOT_FOUND;
  } else {
    err = video_device_open(dev, have_path ? host_path : NULL,
                            type[0] ? type : NULL, alias[0] ? alias : NULL,
                            parent);
  }
  if (err) {
    video_device_release(dev);
    return err;
  }
  sab_wr32(params + 4, dev->id);
  if ((flags & MCI_NOTIFY) && callback) {
    sab_post_guest_message(callback, SAB_MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL,
                           dev->id);
  }
  return 0;
}

static uint32_t tmsf_from_ms(uint32_t track, uint32_t ms) {
  uint32_t total_s = ms / 1000u;
  uint32_t frames = (ms % 1000u) * 75u / 1000u;
  uint32_t minutes = total_s / 60u;
  uint32_t seconds = total_s % 60u;
  if (minutes > 255) minutes = 255;
  if (seconds > 59) seconds = 59;
  return (track & 0xFFu) | (minutes << 8) | (seconds << 16) |
         ((frames & 0xFFu) << 24);
}

/* TMSF position: track number in the low byte, time within the track. */
static uint32_t cd_position_tmsf(struct video_device* dev) {
  uint32_t ms = cd_audio_position_ms(dev);
  uint32_t track = cd_audio_current_track(dev);
  double before = 0.0;
  for (uint32_t i = 0; i < dev->cd_track_count; ++i) {
    if (dev->cd_tracks[i].number == track) break;
    before += dev->cd_tracks[i].duration;
  }
  double within = (double)ms / 1000.0 - before;
  if (within < 0.0) within = 0.0;
  return tmsf_from_ms(track, (uint32_t)(within * 1000.0 + 0.5));
}

static uint32_t do_status_cd(struct video_device* dev, uint32_t item) {
  switch (item) {
    case MCI_STATUS_LENGTH:
      return dev->time_format == MCI_FORMAT_TMSF
                 ? tmsf_from_ms(0, cd_audio_length_ms(dev))
                 : cd_audio_length_ms(dev);
    case MCI_STATUS_POSITION:
      return dev->time_format == MCI_FORMAT_TMSF ? cd_position_tmsf(dev)
                                                 : cd_audio_position_ms(dev);
    case MCI_STATUS_MODE:
      switch (dev->state) {
        case VIDEO_PLAYING:
          return MCI_MODE_PLAY;
        case VIDEO_PAUSED:
          return MCI_MODE_PAUSE;
        default:
          return MCI_MODE_STOP;
      }
    case MCI_STATUS_READY:
      return 1;
    case MCI_STATUS_MEDIA_PRESENT:
      return dev->cd_media_present ? 1u : 0u;
    case MCI_STATUS_TIME_FORMAT:
      return dev->time_format;
    case MCI_STATUS_NUMBER_OF_TRACKS:
      return cd_audio_track_count(dev);
    case MCI_STATUS_CURRENT_TRACK:
      return cd_audio_current_track(dev);
    default:
      return 0xFFFFFFFFu;
  }
}

static uint32_t do_status(struct video_device* dev, uint32_t flags,
                          uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (!(flags & MCI_STATUS_ITEM)) return MCIERR_MISSING_PARAMETER;
  uint32_t item = sab_rd32(params + 8);
  if (dev->cd_audio) {
    uint32_t value = do_status_cd(dev, item);
    if (value == 0xFFFFFFFFu) return MCIERR_UNSUPPORTED_FUNCTION;
    sab_wr32(params + 4, value);
    return 0;
  }
  uint32_t value = 0;
  switch (item) {
    case MCI_STATUS_LENGTH:
      value = frame_to_units(dev, video_device_length_frames(dev));
      break;
    case MCI_STATUS_POSITION:
      value = frame_to_units(dev, video_device_position_frames(dev));
      break;
    case MCI_STATUS_MODE:
      switch (dev->state) {
        case VIDEO_PLAYING:
          value = MCI_MODE_PLAY;
          break;
        case VIDEO_PAUSED:
          value = MCI_MODE_PAUSE;
          break;
        default:
          value = MCI_MODE_STOP;
          break;
      }
      break;
    case MCI_STATUS_READY:
      value = 1;
      break;
    case MCI_STATUS_MEDIA_PRESENT:
      value = dev->cd_audio ? 0 : 1;
      break;
    case MCI_STATUS_TIME_FORMAT:
      value = dev->time_format;
      break;
    case MCI_STATUS_NUMBER_OF_TRACKS:
    case MCI_STATUS_CURRENT_TRACK:
      value = 1;
      break;
    default:
      return MCIERR_UNSUPPORTED_FUNCTION;
  }
  sab_wr32(params + 4, value);
  return 0;
}

static uint32_t do_set(struct video_device* dev, uint32_t flags,
                       uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (flags & MCI_SET_TIME_FORMAT) {
    uint32_t fmt = sab_rd32(params + 4);
    if (dev->cd_audio) {
      if (fmt != MCI_FORMAT_MILLISECONDS && fmt != MCI_FORMAT_TMSF)
        return MCIERR_BAD_TIME_FORMAT;
    } else if (fmt != MCI_FORMAT_MILLISECONDS && fmt != MCI_FORMAT_FRAMES) {
      return MCIERR_BAD_TIME_FORMAT;
    }
    dev->time_format = fmt;
  }
  return 0;
}

static uint32_t do_play(struct video_device* dev, uint32_t flags,
                        uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  uint32_t callback = sab_rd32(params + 0);
  bool notify = (flags & MCI_NOTIFY) != 0 && callback != 0;
  if (dev->cd_audio) {
    bool has_from = (flags & MCI_FROM) != 0;
    bool has_to = (flags & MCI_TO) != 0;
    uint32_t from = has_from ? sab_rd32(params + 4) : 0;
    uint32_t to = has_to ? sab_rd32(params + 8) : 0;
    uint32_t err = cd_audio_play(dev, from, to, has_from, has_to, notify,
                                 notify ? callback : 0);
    if (err == 0 && (flags & MCI_WAIT)) {
      while (dev->state == VIDEO_PLAYING) {
        cd_audio_tick(dev);
        if (dev->state != VIDEO_PLAYING) break;
        sab_pump_events();
        struct timespec ts = {0, 5000000L};
        nanosleep(&ts, NULL);
      }
    }
    return err;
  }
  uint32_t from = video_device_position_frames(dev);
  uint32_t to = video_device_length_frames(dev);
  if (flags & MCI_FROM) from = units_to_frame(dev, sab_rd32(params + 4));
  if (flags & MCI_TO) to = units_to_frame(dev, sab_rd32(params + 8));
  bool wait = (flags & MCI_WAIT) != 0;
  return video_device_play(dev, from, to, wait, notify,
                           notify ? callback : 0);
}

static uint32_t do_seek(struct video_device* dev, uint32_t flags,
                        uint32_t params) {
  if (flags & MCI_SEEK_TO_START) return video_device_seek(dev, 0);
  if (flags & MCI_SEEK_TO_END) {
    if (dev->cd_audio) {
      uint32_t last = dev->cd_track_count ? dev->cd_track_count - 1 : 0;
      return video_device_seek(dev, last);
    }
    return video_device_seek(dev, video_device_length_frames(dev));
  }
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (!(flags & MCI_TO)) return MCIERR_MISSING_PARAMETER;
  if (dev->cd_audio) {
    uint32_t value = sab_rd32(params + 4);
    uint32_t track = dev->time_format == MCI_FORMAT_TMSF ? (value & 0xFFu) : 1u;
    uint32_t index = 0;
    for (uint32_t i = 0; i < dev->cd_track_count; ++i) {
      if (dev->cd_tracks[i].number == track) {
        index = i;
        break;
      }
    }
    return video_device_seek(dev, index);
  }
  return video_device_seek_units(dev, sab_rd32(params + 4), false);
}

static uint32_t do_window(struct video_device* dev, uint32_t flags,
                          uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (flags & MCI_ANIM_WINDOW_HWND) {
    dev->hwnd = sab_rd32(params + 4);
  }
  (void)flags;
  return 0;
}

static uint32_t do_put(struct video_device* dev, uint32_t flags,
                       uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (flags & (MCI_ANIM_RECT | MCI_ANIM_PUT_DESTINATION)) {
    dev->rect[0] = (int32_t)sab_rd32(params + 4);
    dev->rect[1] = (int32_t)sab_rd32(params + 8);
    dev->rect[2] = (int32_t)sab_rd32(params + 12);
    dev->rect[3] = (int32_t)sab_rd32(params + 16);
    dev->have_rect = true;
  }
  return 0;
}

static uint32_t do_where(struct video_device* dev, uint32_t flags,
                         uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (flags & (MCI_ANIM_RECT | MCI_ANIM_WHERE_DESTINATION)) {
    int32_t rect[4];
    if (dev->have_rect) {
      memcpy(rect, dev->rect, sizeof(rect));
    } else {
      rect[0] = 0;
      rect[1] = 0;
      rect[2] = (int32_t)dev->width;
      rect[3] = (int32_t)dev->height;
    }
    sab_wr32(params + 4, (uint32_t)rect[0]);
    sab_wr32(params + 8, (uint32_t)rect[1]);
    sab_wr32(params + 12, (uint32_t)rect[2]);
    sab_wr32(params + 16, (uint32_t)rect[3]);
  }
  return 0;
}

static uint32_t do_getdevcaps(struct video_device* dev, uint32_t flags,
                              uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  if (!(flags & MCI_GETDEVCAPS_ITEM)) return MCIERR_MISSING_PARAMETER;
  uint32_t item = sab_rd32(params + 8);
  uint32_t value = 0;
  switch (item) {
    case MCI_GETDEVCAPS_CAN_RECORD:
      value = 0;
      break;
    case MCI_GETDEVCAPS_HAS_AUDIO:
      value = dev->cd_audio ? 1u : (dev->avi.audio.present ? 1u : 0u);
      break;
    case MCI_GETDEVCAPS_HAS_VIDEO:
      value = dev->cd_audio ? 0u : 1u;
      break;
    case MCI_GETDEVCAPS_DEVICE_TYPE:
      value = dev->cd_audio ? MCI_DEVTYPE_CD_AUDIO : MCI_DEVTYPE_ANIMATION;
      break;
    case MCI_GETDEVCAPS_USES_FILES:
      value = dev->cd_audio ? 0u : 1u;
      break;
    case MCI_GETDEVCAPS_COMPOUND_DEVICE:
      value = dev->cd_audio ? 0u : 1u;
      break;
    case MCI_GETDEVCAPS_CAN_EJECT:
      value = 0;
      break;
    case MCI_GETDEVCAPS_CAN_PLAY:
      value = 1;
      break;
    case MCI_GETDEVCAPS_CAN_SAVE:
      value = 0;
      break;
    default:
      return MCIERR_UNSUPPORTED_FUNCTION;
  }
  sab_wr32(params + 4, value);
  return 0;
}

static uint32_t do_info(struct video_device* dev, uint32_t flags,
                        uint32_t params) {
  if (!params) return MCIERR_NULL_PARAMETER_BLOCK;
  const char* text = NULL;
  if (flags & MCI_INFO_FILE)
    text = dev->element;
  else if (flags & MCI_INFO_PRODUCT)
    text = "Secret Agent Barbie AVI player";
  else if (flags & MCI_INFO_NAME)
    text = dev->alias;
  if (!text) return MCIERR_UNSUPPORTED_FUNCTION;
  uint32_t dest = sab_rd32(params + 4);
  uint32_t cap = sab_rd32(params + 8);
  if (!dest || cap == 0) return MCIERR_MISSING_PARAMETER;
  uint32_t len = (uint32_t)strlen(text);
  if (len + 1 > cap) len = cap - 1;
  for (uint32_t i = 0; i < len; ++i) sab_wr8(dest + i, (uint8_t)text[i]);
  sab_wr8(dest + len, 0);
  return 0;
}

static uint32_t dispatch(uint32_t id, uint32_t msg, uint32_t flags,
                         uint32_t params) {
  if (msg == MCI_OPEN) return do_open(flags, params);

  if (id == MCI_ALL_DEVICE_ID) {
    uint32_t first_error = 0;
    for (uint32_t i = 0; i < VIDEO_MAX_DEVICES; ++i) {
      struct video_device* dev = video_device_lookup(i + 1);
      if (!dev) continue;
      uint32_t err = dispatch(dev->id, msg, flags, params);
      if (err && !first_error) first_error = err;
    }
    return first_error;
  }

  struct video_device* dev = video_device_lookup(id);
  if (!dev) return MCIERR_INVALID_DEVICE_ID;

  video_device_advance(dev);

  switch (msg) {
    case MCI_CLOSE: {
      uint32_t err = video_device_close(dev);
      video_device_release(dev);
      return err;
    }
    case MCI_PLAY:
      return do_play(dev, flags, params);
    case MCI_STOP: {
      uint32_t callback = params ? sab_rd32(params + 0) : 0;
      bool notify = (flags & MCI_NOTIFY) != 0 && callback != 0;
      return video_device_stop(dev, notify, notify ? callback : 0);
    }
    case MCI_PAUSE:
      return video_device_pause(dev);
    case MCI_RESUME:
      return video_device_resume(dev);
    case MCI_SEEK:
      return do_seek(dev, flags, params);
    case MCI_STATUS:
      return do_status(dev, flags, params);
    case MCI_SET:
      return do_set(dev, flags, params);
    case MCI_WINDOW:
      return do_window(dev, flags, params);
    case MCI_PUT:
      return do_put(dev, flags, params);
    case MCI_WHERE:
      return do_where(dev, flags, params);
    case MCI_GETDEVCAPS:
      return do_getdevcaps(dev, flags, params);
    case MCI_INFO:
      return do_info(dev, flags, params);
    case MCI_REALIZE:
      return 0;
    default:
      return MCIERR_UNSUPPORTED_FUNCTION;
  }
}

/* ── Bridge and registration ───────────────────────────────────────────── */
static void mci_send_command_bridge(void) {
  uint32_t id = ARG(0);
  uint32_t msg = ARG(1);
  uint32_t flags = ARG(2);
  uint32_t params = ARG(3);
  g_eax = dispatch(id, msg, flags, params);
  g_edx = 0;
}

static const struct sab_export video_exports[] = {
    {"WINMM.DLL", "mciSendCommandA", 0, mci_send_command_bridge, 16},
};

/* Registers SAB_AMSTREAM!CreateAMMultiMediaStream (implemented in
 * amstream.c); kernel32's CoCreateInstance routes CLSID_AMMultiMediaStream
 * here. */
void video_register_amstream(void);

void sab_register_video(void) {
  sab_register_exports(video_exports,
                       sizeof(video_exports) / sizeof(video_exports[0]));
  video_register_amstream();
}
