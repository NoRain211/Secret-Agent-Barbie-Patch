/* Internal state shared by the MCI front end and the playback engine. */
#ifndef SAB_VIDEO_INT_H
#define SAB_VIDEO_INT_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

#include "audio.h"
#include "avi.h"
#include "cinepak.h"

#define VIDEO_MAX_DEVICES 16
#define VIDEO_RECT_INVALID 0x7fffffff

enum video_state {
  VIDEO_STOPPED = 0,
  VIDEO_PLAYING,
  VIDEO_PAUSED,
};

struct video_device {
  bool used;
  uint32_t id;
  bool cd_audio;

  char element[1024];
  char alias[64];

  avi_file avi;
  bool avi_open;
  cinepak_decoder* cinepak;
  uint8_t* rgba;
  uint32_t width, height;
  uint32_t frame_count;
  double duration;

  uint32_t frame;         /* currently displayed frame */
  uint32_t decoded_frame; /* last successfully decoded frame */
  bool have_frame;

  uint32_t time_format; /* MCI_FORMAT_* */
  uint32_t hwnd;
  bool have_rect;
  int32_t rect[4];

  enum video_state state;
  uint64_t play_start_ns;
  uint32_t play_start_frame;
  uint32_t end_frame;

  bool notify;
  uint32_t notify_hwnd;
  uint32_t abort_mouse_mask;

  audio_decoder* audio;
  SDL_AudioStream* stream;
  uint32_t audio_chunk;
};

struct video_device* video_device_alloc(void);
void video_device_release(struct video_device* dev);
struct video_device* video_device_lookup(uint32_t id);

/* Opens an AVI (type "avivideo") or the silent cdaudio stub.  Returns 0 or an
 * MCI error code. */
uint32_t video_device_open(struct video_device* dev, const char* path,
                           const char* type, const char* alias,
                           uint32_t parent_hwnd);
uint32_t video_device_close(struct video_device* dev);

/* Frame indices are always absolute (0..frame_count).  `to` is exclusive. */
uint32_t video_device_play(struct video_device* dev, uint32_t from,
                           uint32_t to, bool wait, bool notify,
                           uint32_t notify_hwnd);
uint32_t video_device_stop(struct video_device* dev, bool notify,
                           uint32_t notify_hwnd);
uint32_t video_device_pause(struct video_device* dev);
uint32_t video_device_resume(struct video_device* dev);
uint32_t video_device_seek(struct video_device* dev, uint32_t frame);
uint32_t video_device_seek_units(struct video_device* dev, uint32_t units,
                                 bool from_end);

/* Advances non-blocking playback to the wall clock.  Safe to call often. */
void video_device_advance(struct video_device* dev);

uint32_t video_device_length_frames(const struct video_device* dev);
uint32_t video_device_position_frames(struct video_device* dev);
double video_device_frame_period(const struct video_device* dev);
double video_device_position_seconds(struct video_device* dev);

#endif
