#include "sab/testsupport.h"

#include <stdio.h>
#include <string.h>

#include "audio.h"

static avi_stream ms_stream(void) {
  avi_stream s;
  memset(&s, 0, sizeof(s));
  s.present = true;
  s.format_tag = 2;
  s.channels = 2;
  s.sample_rate = 22050;
  s.block_align = 1024;
  s.samples_per_block = 1012;
  s.bits_per_sample = 4;
  s.num_coef = 7;
  static const int16_t coef[7][2] = {{256, 0},  {512, -256}, {0, 0},
                                     {192, 64}, {240, 0},   {460, -208},
                                     {392, -232}};
  memcpy(s.coef, coef, sizeof(coef));
  return s;
}

static void test_ms_adpcm(void) {
  avi_stream s = ms_stream();
  SAB_CHECK(audio_supported(&s));
  audio_decoder* dec = audio_create(&s);
  SAB_CHECK(dec != NULL);
  SAB_CHECK(audio_channels(dec) == 2);
  SAB_CHECK(audio_rate(dec) == 22050);

  uint8_t block[1024];
  memset(block, 0, sizeof(block));
  /* Header: predictors 0,0; deltas 47,44; s1 -530,-185; s2 288,786. */
  static const uint8_t header[14] = {0x00, 0x00, 0x2f, 0x00, 0x2c, 0x00, 0xee,
                                     0xfd, 0x47, 0xff, 0x20, 0x01, 0x12, 0x03};
  memcpy(block, header, sizeof(header));
  static const uint8_t nibbles[24] = {
      0x22, 0x43, 0xa9, 0x77, 0x11, 0x00, 0x0e, 0xff, 0x03, 0xc9, 0x30, 0x74,
      0x00, 0xff, 0x00, 0x03, 0x00, 0x0f, 0x00, 0xf0, 0x36, 0xef, 0x8c, 0x10};
  memcpy(block + 14, nibbles, sizeof(nibbles));

  const int16_t* pcm = NULL;
  uint32_t frames = audio_decode(dec, block, sizeof(block), &pcm);
  SAB_CHECK(frames == 1012);
  SAB_CHECK(pcm != NULL);
  static const int16_t expected[20] = {
      288,  786,  -530, -185, -436, -97,  -268, 20,  -568, -225,
      132,  356,  371,  555,  371,  555,  371,  237, 199,  95};
  for (int i = 0; i < 20; ++i) {
    if (pcm[i] != expected[i])
      sab_fatal("adpcm sample %d = %d, expected %d", i, pcm[i], expected[i]);
  }
  audio_destroy(dec);

  /* A block from the real intro with predictors 3 and 0, checked against
   * FFmpeg's MS ADPCM output. */
  dec = audio_create(&s);
  SAB_CHECK(dec != NULL);
  memset(block, 0, sizeof(block));
  static const uint8_t header2[14] = {0x03, 0x00, 0x36, 0x01, 0x01, 0x01, 0xff,
                                      0xdc, 0x4c, 0xdd, 0xb4, 0xed, 0xd5, 0xec};
  memcpy(block, header2, sizeof(header2));
  static const uint8_t nibbles2[24] = {
      0xd2, 0x23, 0x98, 0x00, 0xf0, 0xef, 0xfe, 0x00, 0xf0, 0xc0, 0xf0, 0x14,
      0x2e, 0x0b, 0x0f, 0xcd, 0x10, 0x77, 0x00, 0x0f, 0x00, 0x00, 0x53, 0xef};
  memcpy(block + 14, nibbles2, sizeof(nibbles2));
  frames = audio_decode(dec, block, sizeof(block), &pcm);
  SAB_CHECK(frames == 1012);
  static const int16_t expected2[20] = {
      -4684, -4907, -8961, -8884, -8821, -8370, -8300, -7680, -10173, -9328,
      -9704, -9328, -10357, -9328, -11155, -9826, -11387, -10720, -11329,
      -10720};
  for (int i = 0; i < 20; ++i) {
    if (pcm[i] != expected2[i])
      sab_fatal("adpcm2 sample %d = %d, expected %d", i, pcm[i], expected2[i]);
  }
  audio_destroy(dec);
}

static void test_pcm(void) {
  avi_stream s;
  memset(&s, 0, sizeof(s));
  s.present = true;
  s.format_tag = 1;
  s.channels = 2;
  s.sample_rate = 44100;
  s.bits_per_sample = 16;
  s.block_align = 4;
  SAB_CHECK(audio_supported(&s));
  audio_decoder* dec = audio_create(&s);
  SAB_CHECK(dec != NULL);
  int16_t samples[6] = {1000, -1000, 2000, -2000, 32767, -32768};
  const int16_t* pcm = NULL;
  uint32_t frames =
      audio_decode(dec, (const uint8_t*)samples, sizeof(samples), &pcm);
  SAB_CHECK(frames == 3);
  for (int i = 0; i < 6; ++i) SAB_CHECK(pcm[i] == samples[i]);
  audio_destroy(dec);

  s.bits_per_sample = 8;
  s.block_align = 2;
  dec = audio_create(&s);
  SAB_CHECK(dec != NULL);
  const uint8_t bytes[4] = {0x80, 0xff, 0x00, 0x80};
  frames = audio_decode(dec, bytes, sizeof(bytes), &pcm);
  SAB_CHECK(frames == 2);
  SAB_CHECK(pcm[0] == 0);
  SAB_CHECK(pcm[1] == 32512);
  SAB_CHECK(pcm[2] == -32768);
  SAB_CHECK(pcm[3] == 0);
  audio_destroy(dec);
}

static void test_ima_adpcm(void) {
  avi_stream s;
  memset(&s, 0, sizeof(s));
  s.present = true;
  s.format_tag = 0x11;
  s.channels = 2;
  s.sample_rate = 22050;
  s.block_align = 1024;
  s.samples_per_block = 1017;
  s.bits_per_sample = 4;
  SAB_CHECK(audio_supported(&s));
  audio_decoder* dec = audio_create(&s);
  SAB_CHECK(dec != NULL);
  uint8_t block[1024];
  memset(block, 0, sizeof(block));
  static const uint8_t data[24] = {
      0x77, 0x77, 0x77, 0x15, 0x77, 0x77, 0x77, 0x15, 0x00, 0x00, 0x88, 0x98,
      0x00, 0x00, 0x88, 0x98, 0x99, 0xba, 0xbc, 0xcb, 0x99, 0xba, 0xbc, 0xcb};
  memcpy(block + 8, data, sizeof(data));
  const int16_t* pcm = NULL;
  uint32_t frames = audio_decode(dec, block, sizeof(block), &pcm);
  SAB_CHECK(frames == 1017);
  static const int16_t expected[24] = {
      0, 0, 13, 13, 43, 43, 106, 106, 242, 242, 536, 536,
      1167, 1167, 2162, 2162, 2559, 2559, 2679, 2679, 2788, 2788, 2887, 2887};
  for (int i = 0; i < 24; ++i) {
    if (pcm[i] != expected[i])
      sab_fatal("ima sample %d = %d, expected %d", i, pcm[i], expected[i]);
  }
  audio_destroy(dec);
}

static void test_unsupported(void) {
  avi_stream s;
  memset(&s, 0, sizeof(s));
  s.present = true;
  s.format_tag = 0x55;
  s.channels = 2;
  SAB_CHECK(!audio_supported(&s));
  SAB_CHECK(audio_create(&s) == NULL);
}

int main(void) {
  sab_test_init();
  test_ms_adpcm();
  test_pcm();
  test_ima_adpcm();
  test_unsupported();
  puts("audio tests passed");
  return 0;
}
