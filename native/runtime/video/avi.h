/* AVI (RIFF) demuxer for the cutscene player.
 *
 * Handles plain AVI 1.0 files: hdrl/avih, strl/strh/strf, movi (including
 * nested LIST rec chunks), odd-size padding, and idx1 as a fallback index.
 * The whole file is held in memory; cutscenes are a few tens of megabytes.
 */
#ifndef SAB_VIDEO_AVI_H
#define SAB_VIDEO_AVI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  bool present;
  uint32_t type;    /* 'vids' or 'auds' */
  uint32_t handler; /* FourCC from strh */
  uint32_t scale, rate;  /* frame/sample rate = rate / scale */
  uint32_t length;       /* frames or samples from strh */
  uint32_t sample_size;  /* dwSampleSize */

  /* Video (BITMAPINFOHEADER). */
  uint32_t width, height;
  uint32_t bit_count;
  uint32_t compression; /* 0 = BI_RGB, 3 = BI_BITFIELDS, 'cvid', ... */
  uint32_t image_size;
  uint32_t red_mask, green_mask, blue_mask;
  bool top_down;
  uint32_t palette_count;
  uint32_t palette[256]; /* XRGB entries from the BITMAPINFOHEADER */

  /* Audio (WAVEFORMATEX). */
  uint16_t format_tag;
  uint16_t channels;
  uint16_t bits_per_sample;
  uint16_t block_align;
  uint32_t sample_rate;
  uint32_t avg_bytes_per_sec;
  uint16_t samples_per_block;
  uint16_t num_coef;
  int16_t coef[7][2];
} avi_stream;

typedef struct {
  uint32_t offset; /* file offset of the chunk's data */
  uint32_t size;
  uint64_t start_sample; /* audio only: first PCM sample */
} avi_chunk;

typedef struct {
  uint8_t* data;
  size_t size;
  bool owns_data;

  avi_stream video;
  avi_stream audio;
  uint32_t video_stream_index;
  uint32_t audio_stream_index;
  int32_t video_stream;
  int32_t audio_stream;

  uint32_t usec_per_frame;
  uint32_t frame_count;
  avi_chunk* frames;

  uint32_t audio_chunk_count;
  avi_chunk* audio_chunks;

  /* Duration in seconds of the video stream. */
  double duration;
} avi_file;

/* Opens a file from disk (case-sensitive path as given). */
bool avi_open(avi_file* avi, const char* path);
/* Opens a file already in memory.  `data` must outlive the avi_file and is
 * not copied; avi_close() will not free it. */
bool avi_open_memory(avi_file* avi, const uint8_t* data, size_t size);
void avi_close(avi_file* avi);

/* Frame helpers (index 0..frame_count-1). */
const uint8_t* avi_frame_data(const avi_file* avi, uint32_t index,
                              uint32_t* size);
double avi_frame_time(const avi_file* avi, uint32_t index);
uint32_t avi_frame_at_time(const avi_file* avi, double seconds);

/* Audio chunk helpers. */
const uint8_t* avi_audio_data(const avi_file* avi, uint32_t index,
                              uint32_t* size);
uint64_t avi_audio_start_sample(const avi_file* avi, uint32_t index);

/* True when the codec is one this module can decode. */
bool avi_video_supported(const avi_file* avi);

/* Number of samples in `bytes` of the audio stream, used for timing. */
uint64_t avi_audio_samples(const avi_file* avi, uint64_t bytes);

#endif
