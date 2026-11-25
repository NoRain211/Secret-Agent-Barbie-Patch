/* Small AVI writer used by the video module's unit tests. */
#ifndef SAB_VIDEO_TEST_AVI_BUILDER_H
#define SAB_VIDEO_TEST_AVI_BUILDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint8_t** data;
  uint32_t* size;
  uint32_t count;
  uint32_t cap;
} avi_builder_list;

typedef struct {
  uint32_t width, height, fps;
  uint32_t compression;
  uint16_t bit_count;
  bool video_top_down;
  uint32_t palette_count;
  uint32_t palette[256];

  bool have_audio;
  uint16_t audio_tag;
  uint16_t channels;
  uint16_t bits;
  uint16_t block_align;
  uint32_t sample_rate;
  uint16_t samples_per_block;
  uint16_t num_coef;
  int16_t coef[7][2];

  avi_builder_list video;
  avi_builder_list audio;
} avi_builder;

void avi_builder_init(avi_builder* b, uint32_t width, uint32_t height,
                      uint32_t fps);
void avi_builder_video_format(avi_builder* b, uint32_t compression,
                              uint16_t bit_count);
void avi_builder_palette(avi_builder* b, const uint32_t* colors, uint32_t count);
void avi_builder_audio_pcm(avi_builder* b, uint16_t channels,
                           uint32_t sample_rate, uint16_t bits);
void avi_builder_audio_ms_adpcm(avi_builder* b, uint16_t channels,
                                uint32_t sample_rate, uint16_t block_align,
                                uint16_t samples_per_block);
bool avi_builder_add_video(avi_builder* b, const void* data, uint32_t size);
bool avi_builder_add_audio(avi_builder* b, const void* data, uint32_t size);

/* Builds the file into malloc'ed memory.  Returns NULL on failure. */
uint8_t* avi_builder_finish(avi_builder* b, size_t* out_size);
void avi_builder_free(avi_builder* b);

#endif
