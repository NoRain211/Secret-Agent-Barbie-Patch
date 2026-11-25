#include "sab/testsupport.h"
#include "tests/avi_builder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avi.h"

static void test_basic(void) {
  avi_builder b;
  avi_builder_init(&b, 320, 240, 15);
  const uint8_t frame0[5] = {0, 0, 0xaa, 0xbb, 0xcc};
  const uint8_t frame1[6] = {0, 0, 1, 2, 3, 4};
  const uint8_t frame2[7] = {0, 0, 5, 6, 7, 8, 9};
  SAB_CHECK(avi_builder_add_video(&b, frame0, sizeof(frame0)));
  SAB_CHECK(avi_builder_add_video(&b, frame1, sizeof(frame1)));
  SAB_CHECK(avi_builder_add_video(&b, frame2, sizeof(frame2)));
  avi_builder_audio_pcm(&b, 2, 22050, 16);
  uint8_t pcm[400];
  memset(pcm, 0x11, sizeof(pcm));
  SAB_CHECK(avi_builder_add_audio(&b, pcm, sizeof(pcm)));
  memset(pcm, 0x22, sizeof(pcm));
  SAB_CHECK(avi_builder_add_audio(&b, pcm, sizeof(pcm)));

  size_t size = 0;
  uint8_t* file = avi_builder_finish(&b, &size);
  SAB_CHECK(file != NULL);
  avi_file avi;
  SAB_CHECK(avi_open_memory(&avi, file, size));
  SAB_CHECK(avi.video.present);
  SAB_CHECK(avi.video.compression == 0x64697663u); /* cvid */
  SAB_CHECK(avi.video.width == 320 && avi.video.height == 240);
  SAB_CHECK(avi.frame_count == 3);
  uint32_t fsize = 0;
  const uint8_t* f0 = avi_frame_data(&avi, 0, &fsize);
  SAB_CHECK(fsize == sizeof(frame0) && memcmp(f0, frame0, fsize) == 0);
  const uint8_t* f2 = avi_frame_data(&avi, 2, &fsize);
  SAB_CHECK(fsize == sizeof(frame2) && memcmp(f2, frame2, fsize) == 0);
  double t1 = avi_frame_time(&avi, 1);
  SAB_CHECK(t1 > 0.066 && t1 < 0.067);
  SAB_CHECK(avi_frame_at_time(&avi, 0.0) == 0);
  SAB_CHECK(avi_frame_at_time(&avi, 0.07) == 1);
  SAB_CHECK(avi_frame_at_time(&avi, 100.0) == 2);

  SAB_CHECK(avi.audio.present);
  SAB_CHECK(avi.audio.format_tag == 1);
  SAB_CHECK(avi.audio.channels == 2);
  SAB_CHECK(avi.audio_chunk_count == 2);
  SAB_CHECK(avi_audio_start_sample(&avi, 0) == 0);
  SAB_CHECK(avi_audio_start_sample(&avi, 1) == 100);
  SAB_CHECK(avi_audio_samples(&avi, 400) == 100);
  const uint8_t* a1 = avi_audio_data(&avi, 1, &fsize);
  SAB_CHECK(fsize == 400 && a1[0] == 0x22);

  avi_close(&avi);
  free(file);
  avi_builder_free(&b);
}

static void test_dib_palette(void) {
  avi_builder b;
  avi_builder_init(&b, 16, 16, 10);
  avi_builder_video_format(&b, 0, 8);
  uint32_t colors[4] = {0x000000, 0x0000ff, 0x00ff00, 0xff0000};
  avi_builder_palette(&b, colors, 4);
  uint8_t frame[16 * 16] = {0};
  frame[0] = 3;
  SAB_CHECK(avi_builder_add_video(&b, frame, sizeof(frame)));
  size_t size = 0;
  uint8_t* file = avi_builder_finish(&b, &size);
  SAB_CHECK(file != NULL);
  avi_file avi;
  SAB_CHECK(avi_open_memory(&avi, file, size));
  SAB_CHECK(avi.video.compression == 0);
  SAB_CHECK(avi.video.bit_count == 8);
  SAB_CHECK(avi.video.palette_count == 4);
  SAB_CHECK(avi.video.palette[1] == 0x0000ff);
  SAB_CHECK(avi_video_supported(&avi));
  avi_close(&avi);
  free(file);
  avi_builder_free(&b);
}

static void test_malformed(void) {
  avi_file avi;
  const uint8_t junk[64] = {0};
  SAB_CHECK(!avi_open_memory(&avi, junk, sizeof(junk)));
  const uint8_t riff[12] = {'R', 'I', 'F', 'F', 4, 0, 0, 0,
                            'A', 'V', 'I', ' '};
  SAB_CHECK(!avi_open_memory(&avi, riff, sizeof(riff)));
  SAB_CHECK(!avi_open_memory(&avi, NULL, 0));
}

int main(void) {
  sab_test_init();
  test_basic();
  test_dib_palette();
  test_malformed();
  puts("avi tests passed");
  return 0;
}
