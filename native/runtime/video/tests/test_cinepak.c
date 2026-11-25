#include "sab/testsupport.h"

#include <stdio.h>
#include <string.h>

#include "cinepak.h"

typedef struct {
  uint8_t d[8192];
  size_t n;
} fbuf;

static void put8(fbuf* b, uint8_t v) { b->d[b->n++] = v; }

static void put16be(fbuf* b, uint16_t v) {
  b->d[b->n++] = (uint8_t)(v >> 8);
  b->d[b->n++] = (uint8_t)v;
}

static void put24be(fbuf* b, uint32_t v) {
  b->d[b->n++] = (uint8_t)(v >> 16);
  b->d[b->n++] = (uint8_t)(v >> 8);
  b->d[b->n++] = (uint8_t)v;
}

static void putbytes(fbuf* b, const void* p, size_t n) {
  memcpy(b->d + b->n, p, n);
  b->n += n;
}

static size_t begin_chunk(fbuf* b, uint8_t id) {
  put8(b, id);
  size_t at = b->n;
  put24be(b, 0);
  return at;
}

static void end_chunk(fbuf* b, size_t at) {
  uint32_t size = (uint32_t)(b->n - (at - 1));
  b->d[at] = (uint8_t)(size >> 16);
  b->d[at + 1] = (uint8_t)(size >> 8);
  b->d[at + 2] = (uint8_t)size;
}

static size_t begin_strip(fbuf* b, uint16_t y0, uint16_t y1, uint16_t x0,
                          uint16_t x1) {
  size_t at = b->n;
  put16be(b, 0x1000);
  put16be(b, 0);
  put16be(b, y0);
  put16be(b, x0);
  put16be(b, y1);
  put16be(b, x1);
  return at;
}

static void end_strip(fbuf* b, size_t at) {
  uint16_t size = (uint16_t)(b->n - at);
  b->d[at + 2] = (uint8_t)(size >> 8);
  b->d[at + 3] = (uint8_t)size;
}

static size_t begin_frame(fbuf* b, uint8_t flags, uint16_t w, uint16_t h,
                          uint16_t strips) {
  b->n = 0;
  put8(b, flags);
  size_t size_at = b->n;
  put24be(b, 0);
  put16be(b, w);
  put16be(b, h);
  put16be(b, strips);
  return size_at;
}

static void end_frame(fbuf* b, size_t size_at) {
  uint32_t size = (uint32_t)b->n;
  b->d[size_at] = (uint8_t)(size >> 16);
  b->d[size_at + 1] = (uint8_t)(size >> 8);
  b->d[size_at + 2] = (uint8_t)size;
}

static void add_gray_entry(fbuf* b, uint8_t y) {
  put8(b, y);
  put8(b, y);
  put8(b, y);
  put8(b, y);
  put8(b, 0);
  put8(b, 0);
}

static void add_gray4_entry(fbuf* b, uint8_t y) {
  put8(b, y);
  put8(b, y);
  put8(b, y);
  put8(b, y);
}

static void expect_pixel(const cinepak_decoder* dec, int x, int y, int v) {
  const uint8_t* p = cinepak_rgba((cinepak_decoder*)(uintptr_t)dec) +
                     ((size_t)y * cinepak_width(dec) + (size_t)x) * 4;
  if (p[0] != v || p[1] != v || p[2] != v || p[3] != 255) {
    sab_fatal("pixel (%d,%d) = %u,%u,%u,%u, expected %d", x, y, p[0], p[1],
              p[2], p[3], v);
  }
}

static void test_v1(void) {
  cinepak_decoder* dec = cinepak_create(8, 8);
  SAB_CHECK(dec != NULL);
  fbuf f;
  size_t fs = begin_frame(&f, 0, 8, 8, 1);
  size_t st = begin_strip(&f, 0, 8, 0, 8);
  size_t cb = begin_chunk(&f, 0x22);
  add_gray_entry(&f, 10);
  add_gray_entry(&f, 200);
  end_chunk(&f, cb);
  size_t vec = begin_chunk(&f, 0x32);
  const uint8_t indices[4] = {0, 1, 0, 1};
  putbytes(&f, indices, 4);
  end_chunk(&f, vec);
  end_strip(&f, st);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) expect_pixel(dec, x, y, 10);
  for (int y = 0; y < 4; ++y)
    for (int x = 4; x < 8; ++x) expect_pixel(dec, x, y, 200);
  for (int y = 4; y < 8; ++y)
    for (int x = 0; x < 4; ++x) expect_pixel(dec, x, y, 10);
  for (int y = 4; y < 8; ++y)
    for (int x = 4; x < 8; ++x) expect_pixel(dec, x, y, 200);
  cinepak_destroy(dec);
}

static void test_v4_and_mixed(void) {
  cinepak_decoder* dec = cinepak_create(8, 8);
  SAB_CHECK(dec != NULL);
  fbuf f;
  size_t fs = begin_frame(&f, 0, 8, 8, 1);
  size_t st = begin_strip(&f, 0, 8, 0, 8);
  size_t cb0 = begin_chunk(&f, 0x20);
  add_gray_entry(&f, 100);
  end_chunk(&f, cb0);
  size_t cb1 = begin_chunk(&f, 0x22);
  add_gray_entry(&f, 50);
  end_chunk(&f, cb1);
  size_t vec = begin_chunk(&f, 0x30);
  /* One flag word: block 0 = V1, block 1 = V4 (MSB first). */
  put8(&f, 0x40);
  put8(&f, 0x00);
  put8(&f, 0x00);
  put8(&f, 0x00);
  put8(&f, 0); /* block 0 V1 index -> gray 50 */
  put8(&f, 0); /* block 1 V4 indices -> four gray 100 quadrants */
  put8(&f, 0);
  put8(&f, 0);
  put8(&f, 0);
  end_chunk(&f, vec);
  end_strip(&f, st);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));
  expect_pixel(dec, 0, 0, 50);
  expect_pixel(dec, 3, 3, 50);
  expect_pixel(dec, 4, 0, 100);
  expect_pixel(dec, 7, 3, 100);
  expect_pixel(dec, 6, 2, 100);
  cinepak_destroy(dec);
}

static void test_v4_only(void) {
  cinepak_decoder* dec = cinepak_create(4, 4);
  SAB_CHECK(dec != NULL);
  fbuf f;
  size_t fs = begin_frame(&f, 0, 4, 4, 1);
  size_t st = begin_strip(&f, 0, 4, 0, 4);
  size_t cb = begin_chunk(&f, 0x20);
  add_gray_entry(&f, 10);
  add_gray_entry(&f, 20);
  add_gray_entry(&f, 30);
  add_gray_entry(&f, 40);
  end_chunk(&f, cb);
  size_t vec = begin_chunk(&f, 0x34);
  const uint8_t idx[4] = {0, 1, 2, 3};
  putbytes(&f, idx, 4);
  end_chunk(&f, vec);
  end_strip(&f, st);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));
  expect_pixel(dec, 0, 0, 10);
  expect_pixel(dec, 3, 1, 20);
  expect_pixel(dec, 1, 3, 30);
  expect_pixel(dec, 3, 3, 40);
  cinepak_destroy(dec);
}

static void test_skip_and_selective(void) {
  cinepak_decoder* dec = cinepak_create(8, 8);
  SAB_CHECK(dec != NULL);
  fbuf f;
  /* Seed both books and paint all four blocks gray 10. */
  size_t fs = begin_frame(&f, 0, 8, 8, 1);
  size_t st = begin_strip(&f, 0, 8, 0, 8);
  size_t cb0 = begin_chunk(&f, 0x22);
  add_gray_entry(&f, 10);
  add_gray_entry(&f, 200);
  end_chunk(&f, cb0);
  size_t vec = begin_chunk(&f, 0x32);
  const uint8_t zero[4] = {0, 0, 0, 0};
  putbytes(&f, zero, 4);
  end_chunk(&f, vec);
  end_strip(&f, st);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));

  /* 0x33: skip bits; only block 0 coded, using index 1. */
  fs = begin_frame(&f, 0, 8, 8, 1);
  st = begin_strip(&f, 0, 8, 0, 8);
  vec = begin_chunk(&f, 0x33);
  put8(&f, 0x80); /* block 0 present, others skipped */
  put8(&f, 0x00);
  put8(&f, 0x00);
  put8(&f, 0x00);
  put8(&f, 1);
  end_chunk(&f, vec);
  end_strip(&f, st);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));
  expect_pixel(dec, 0, 0, 200);
  expect_pixel(dec, 5, 5, 10); /* untouched */

  /* Selective 0x21 updates book 0 entry 0, then 0x34 paints it. */
  fs = begin_frame(&f, 0, 8, 8, 1);
  st = begin_strip(&f, 0, 8, 0, 8);
  size_t cb = begin_chunk(&f, 0x21);
  put8(&f, 0x80); /* mask: entry 0 present */
  put8(&f, 0x00);
  put8(&f, 0x00);
  put8(&f, 0x00);
  add_gray_entry(&f, 77);
  end_chunk(&f, cb);
  vec = begin_chunk(&f, 0x34);
  for (int i = 0; i < 16; ++i) put8(&f, 0);
  end_chunk(&f, vec);
  end_strip(&f, st);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));
  expect_pixel(dec, 0, 0, 77);
  expect_pixel(dec, 7, 7, 77);
  cinepak_destroy(dec);
}

static void test_gray_codebook_and_strips(void) {
  cinepak_decoder* dec = cinepak_create(8, 8);
  SAB_CHECK(dec != NULL);
  fbuf f;
  size_t fs = begin_frame(&f, 0, 8, 8, 2);
  /* Two 4-line strips stacked automatically (y0 == 0). */
  size_t s0 = begin_strip(&f, 0, 4, 0, 8);
  size_t cb0 = begin_chunk(&f, 0x26); /* grayscale, one-vector book */
  add_gray4_entry(&f, 33);
  add_gray4_entry(&f, 44);
  end_chunk(&f, cb0);
  size_t v0 = begin_chunk(&f, 0x32);
  const uint8_t idx0[2] = {0, 0};
  putbytes(&f, idx0, 2);
  end_chunk(&f, v0);
  end_strip(&f, s0);
  size_t s1 = begin_strip(&f, 0, 4, 0, 8);
  size_t cb1 = begin_chunk(&f, 0x26);
  add_gray4_entry(&f, 66);
  add_gray4_entry(&f, 77);
  end_chunk(&f, cb1);
  size_t v1 = begin_chunk(&f, 0x32);
  const uint8_t idx1[2] = {1, 1};
  putbytes(&f, idx1, 2);
  end_chunk(&f, v1);
  end_strip(&f, s1);
  end_frame(&f, fs);
  SAB_CHECK(cinepak_decode_frame(dec, f.d, f.n));
  expect_pixel(dec, 0, 0, 33);
  expect_pixel(dec, 7, 3, 33);
  expect_pixel(dec, 0, 4, 77);
  expect_pixel(dec, 7, 7, 77);
  cinepak_destroy(dec);
}

static void test_truncated(void) {
  cinepak_decoder* dec = cinepak_create(16, 16);
  SAB_CHECK(dec != NULL);
  uint8_t tiny[12] = {0};
  SAB_CHECK(cinepak_decode_frame(dec, tiny, 12));
  SAB_CHECK(!cinepak_decode_frame(dec, tiny, 4));
  cinepak_destroy(dec);
}

int main(void) {
  sab_test_init();
  test_v1();
  test_v4_and_mixed();
  test_v4_only();
  test_skip_and_selective();
  test_gray_codebook_and_strips();
  test_truncated();
  puts("cinepak tests passed");
  return 0;
}
