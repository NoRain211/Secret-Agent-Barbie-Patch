/* Pure mixer tests: volume in hundredths of a dB, DirectSound pan law,
 * 8/16-bit mono/stereo decoding, linear resampling, looping, stopping at the
 * end, and summing several sources. Synthetic buffers only. */
#include <math.h>
#include <string.h>

#include "mixer.h"
#include "sab/testsupport.h"

static float out[1024 * DS_MIX_OUT_CHANNELS];

static int close_to(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static void test_volume_mapping(void) {
  /* 0 = full scale, -10000 = silence, otherwise -value/100 dB. */
  SAB_CHECK(close_to(ds_mix_volume_gain(0), 1.0f, 1e-6f));
  SAB_CHECK(close_to(ds_mix_volume_gain(-600), powf(10.0f, -0.3f), 1e-5f));
  SAB_CHECK(close_to(ds_mix_volume_gain(-602), 0.5f, 0.002f));
  SAB_CHECK(close_to(ds_mix_volume_gain(-2000), 0.1f, 1e-5f));
  SAB_CHECK(ds_mix_volume_gain(-10000) == 0.0f);
  SAB_CHECK(ds_mix_volume_gain(-20000) == 0.0f);
  SAB_CHECK(ds_mix_volume_gain(500) == 1.0f);
}

static void test_pan_law(void) {
  float l, r;

  ds_mix_pan_gains(0.0f, &l, &r);
  SAB_CHECK(close_to(l, 1.0f, 1e-6f) && close_to(r, 1.0f, 1e-6f));

  ds_mix_pan_gains(1.0f, &l, &r);
  SAB_CHECK(l == 0.0f && close_to(r, 1.0f, 1e-6f));

  ds_mix_pan_gains(-1.0f, &l, &r);
  SAB_CHECK(close_to(l, 1.0f, 1e-6f) && r == 0.0f);

  /* Half pan = 50 dB down on the far channel. */
  ds_mix_pan_gains(0.5f, &l, &r);
  SAB_CHECK(close_to(l, powf(10.0f, -2.5f), 1e-5f));
  SAB_CHECK(close_to(r, 1.0f, 1e-6f));

  ds_mix_pan_gains(-0.5f, &l, &r);
  SAB_CHECK(close_to(l, 1.0f, 1e-6f));
  SAB_CHECK(close_to(r, powf(10.0f, -2.5f), 1e-5f));

  /* Out of range clamps. */
  ds_mix_pan_gains(3.0f, &l, &r);
  SAB_CHECK(l == 0.0f && close_to(r, 1.0f, 1e-6f));
}

static void test_mono16(void) {
  static int16_t pcm[4] = {16384, 16384, 16384, 16384}; /* 0.5 */
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 4, .fmt = {1, 16}, .pos = 0.0, .step = 1.0,
      .gain = 1.0f, .pan = 0.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  SAB_CHECK(ds_mix_run(list, 1, out, 4) == 0); /* the 4-frame buffer ends exactly */
  for (int i = 0; i < 4; ++i) {
    SAB_CHECK(close_to(out[2 * i], 0.5f, 1e-4f));
    SAB_CHECK(close_to(out[2 * i + 1], 0.5f, 1e-4f));
  }
  SAB_CHECK(!s.playing);
  SAB_CHECK(s.pos == 0.0);
}

static void test_stereo16(void) {
  static int16_t pcm[4] = {8192, -16384, 8192, -16384}; /* L 0.25, R -0.5 */
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 2, .fmt = {2, 16}, .pos = 0.0, .step = 1.0,
      .gain = 1.0f, .pan = 0.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 2);
  SAB_CHECK(close_to(out[0], 0.25f, 1e-4f));
  SAB_CHECK(close_to(out[1], -0.5f, 1e-4f));
  SAB_CHECK(close_to(out[2], 0.25f, 1e-4f));
  SAB_CHECK(close_to(out[3], -0.5f, 1e-4f));
}

static void test_pcm8_unsigned(void) {
  static uint8_t pcm[2] = {192, 64}; /* 0.5 and -0.5 */
  struct ds_mix_source s = {
      .data = pcm, .frames = 2, .fmt = {1, 8}, .pos = 0.0, .step = 1.0,
      .gain = 1.0f, .pan = 0.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 2);
  SAB_CHECK(close_to(out[0], 0.5f, 1e-4f));
  SAB_CHECK(close_to(out[2], -0.5f, 1e-4f));
}

static void test_resampling_half_rate(void) {
  /* Source at half the output rate: step 0.5, linear interpolation between
   * adjacent frames. */
  static int16_t pcm[3] = {0, 16384, 32767};
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 3, .fmt = {1, 16}, .pos = 0.0, .step = 0.5,
      .gain = 1.0f, .pan = 0.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 4);
  SAB_CHECK(close_to(out[0], 0.0f, 1e-4f));
  SAB_CHECK(close_to(out[2], 0.25f, 1e-4f)); /* halfway from 0 to 0.5 */
  SAB_CHECK(close_to(out[4], 0.5f, 1e-4f));
  SAB_CHECK(close_to(out[6], 0.75f, 1e-4f));
  SAB_CHECK(s.playing);
  SAB_CHECK(close_to((float)s.pos, 2.0f, 1e-6f));
}

static void test_resampling_double_rate(void) {
  /* Source at twice the output rate: step 2.0, frames are skipped. */
  static int16_t pcm[8] = {0, 1000, 2000, 3000, 4000, 5000, 6000, 7000};
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 8, .fmt = {1, 16}, .pos = 0.0, .step = 2.0,
      .gain = 1.0f, .pan = 0.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 3);
  SAB_CHECK(close_to(out[0], 0.0f, 1e-5f));
  SAB_CHECK(close_to(out[2], 2000.0f / 32768.0f, 1e-4f));
  SAB_CHECK(close_to(out[4], 4000.0f / 32768.0f, 1e-4f));
}

static void test_looping(void) {
  static int16_t pcm[4] = {4096, 8192, 12288, 16384};
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 4, .fmt = {1, 16}, .pos = 0.0, .step = 1.0,
      .gain = 1.0f, .pan = 0.0f, .looping = true, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 10);
  for (int i = 0; i < 10; ++i) {
    float expected = (float)(4096 * ((i % 4) + 1)) / 32768.0f;
    SAB_CHECK(close_to(out[2 * i], expected, 1e-4f));
  }
  SAB_CHECK(s.playing);
  SAB_CHECK(close_to((float)s.pos, 2.0f, 1e-6f));
}

static void test_stop_at_end(void) {
  static int16_t pcm[4] = {1000, 2000, 3000, 4000};
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 4, .fmt = {1, 16}, .pos = 0.0, .step = 1.0,
      .gain = 1.0f, .pan = 0.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 8);
  /* Frames 0..3 carry the samples, 4..7 are silence. */
  SAB_CHECK(close_to(out[0], 1000.0f / 32768.0f, 1e-4f));
  SAB_CHECK(close_to(out[6], 4000.0f / 32768.0f, 1e-4f));
  for (int i = 8; i < 16; ++i) SAB_CHECK(out[i] == 0.0f);
  SAB_CHECK(!s.playing);
  SAB_CHECK(s.pos == 0.0);
}

static void test_gain_and_pan(void) {
  static int16_t pcm[2] = {16384, 16384};
  struct ds_mix_source s = {
      .data = (const uint8_t*)pcm, .frames = 2, .fmt = {1, 16}, .pos = 0.0, .step = 1.0,
      .gain = 0.5f, .pan = 1.0f, .looping = false, .playing = true};
  struct ds_mix_source* list[1] = {&s};

  ds_mix_run(list, 1, out, 2);
  SAB_CHECK(out[0] == 0.0f);              /* hard right: left silent */
  SAB_CHECK(close_to(out[1], 0.25f, 1e-4f)); /* 0.5 gain * 0.5 sample */
}

static void test_sum_of_sources(void) {
  static int16_t a[2] = {8192, 8192};   /* 0.25 */
  static int16_t b[2] = {16384, 16384}; /* 0.5 */
  struct ds_mix_source sa = {.data = (const uint8_t*)a, .frames = 2, .fmt = {1, 16}, .step = 1.0,
                             .gain = 1.0f, .pan = 0.0f, .playing = true};
  struct ds_mix_source sb = {.data = (const uint8_t*)b, .frames = 2, .fmt = {1, 16}, .step = 1.0,
                             .gain = 1.0f, .pan = 0.0f, .playing = true};
  struct ds_mix_source* list[2] = {&sa, &sb};

  SAB_CHECK(ds_mix_run(list, 2, out, 1) == 2);
  SAB_CHECK(close_to(out[0], 0.75f, 1e-4f));
  SAB_CHECK(close_to(out[1], 0.75f, 1e-4f));
}

static void test_8bit_matches_16bit(void) {
  /* The same square wave coded as 8-bit unsigned and 16-bit signed must mix
   * to nearly the same output. */
  static uint8_t p8[8] = {255, 255, 255, 255, 0, 0, 0, 0};
  static int16_t p16[8] = {32767, 32767, 32767, 32767, -32768, -32768, -32768, -32768};
  struct ds_mix_source s8 = {.data = p8, .frames = 8, .fmt = {1, 8}, .step = 1.0, .gain = 1.0f, .playing = true};
  struct ds_mix_source s16 = {.data = (const uint8_t*)p16, .frames = 8, .fmt = {1, 16}, .step = 1.0, .gain = 1.0f, .playing = true};
  struct ds_mix_source* l8[1] = {&s8};
  struct ds_mix_source* l16[1] = {&s16};
  float out8[8 * 2], out16[8 * 2];

  ds_mix_run(l8, 1, out8, 8);
  ds_mix_run(l16, 1, out16, 8);
  for (int i = 0; i < 16; ++i) SAB_CHECK(fabsf(out8[i] - out16[i]) <= 1.0f / 128.0f);
}

static void test_silent_and_empty(void) {
  static int16_t pcm[2] = {1234, 5678};
  struct ds_mix_source stopped = {.data = (const uint8_t*)pcm, .frames = 2, .fmt = {1, 16}, .step = 1.0, .playing = false};
  struct ds_mix_source empty = {.data = NULL, .frames = 0, .fmt = {1, 16}, .step = 1.0, .playing = true};
  struct ds_mix_source* list[2] = {&stopped, &empty};

  /* Pre-fill the output to prove ds_mix_run zeroes it. */
  for (int i = 0; i < 4; ++i) out[i] = 1.0f;
  SAB_CHECK(ds_mix_run(list, 2, out, 2) == 0);
  for (int i = 0; i < 4; ++i) SAB_CHECK(out[i] == 0.0f);
}

int main(void) {
  test_volume_mapping();
  test_pan_law();
  test_mono16();
  test_stereo16();
  test_pcm8_unsigned();
  test_resampling_half_rate();
  test_resampling_double_rate();
  test_looping();
  test_stop_at_end();
  test_gain_and_pan();
  test_sum_of_sources();
  test_8bit_matches_16bit();
  test_silent_and_empty();
  return 0;
}
