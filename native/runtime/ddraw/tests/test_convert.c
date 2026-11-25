/* Pure conversion tests: every sab_pixel_format round trips through RGBA8,
 * color keys become transparent, and DDPIXELFORMAT descriptors map both ways.
 * No guest memory or GL needed. */
#include <stdio.h>
#include <string.h>

#include "ddraw_internal.h"
#include "sab/testsupport.h"

static const struct {
  enum sab_pixel_format format;
  const char* name;
  uint32_t bytes;
  uint32_t values[8];
} k_formats[] = {
    {SAB_FMT_RGB565, "RGB565", 2, {0x0000, 0xFFFF, 0xF800, 0x07E0, 0x001F, 0x8410, 0x1234, 0}},

    {SAB_FMT_XRGB1555, "XRGB1555", 2, {0x0000, 0x7FFF, 0x7C00, 0x03E0, 0x001F, 0x4210, 0x1234, 0}},

    {SAB_FMT_ARGB1555, "ARGB1555", 2, {0x8000, 0xFFFF, 0x7C00, 0x83E0, 0x801F, 0xC210, 0x1234, 0}},

    {SAB_FMT_ARGB4444, "ARGB4444", 2, {0xF000, 0xFFFF, 0x0F00, 0x00F0, 0x000F, 0x8123, 0x1234, 0}},

    {SAB_FMT_XRGB8888, "XRGB8888", 4, {0x00000000, 0x00FFFFFF, 0x00123456, 0x00ABCDEF, 0x00FF0000, 0x0000FF00, 0x000000FF, 0}},

    {SAB_FMT_ARGB8888, "ARGB8888", 4, {0xFF000000, 0xFFFFFFFF, 0x80123456, 0x00ABCDEF, 0xFFFF0000, 0x7F00FF00, 0x010000FF, 0}},

    {SAB_FMT_PAL8, "PAL8", 1, {0, 1, 2, 3, 127, 128, 254, 255}},

    {SAB_FMT_Z16, "Z16", 2, {0x0000, 0xFFFF, 0x1234, 0x8000, 0x00FF, 0xFF00, 0x0001, 0x7FFF}},

    {SAB_FMT_Z24S8, "Z24S8", 4, {0x00000000, 0xFFFFFFFF, 0x12345678, 0x80000000, 0x00FFFFFF, 0x000000FF, 0xFF000000, 0x01020304}},

    {SAB_FMT_Z32, "Z32", 4, {0x00000000, 0xFFFFFFFF, 0x12345678, 0x80000000, 0x00FFFFFF, 0x000000FF, 0xFF000000, 0x01020304}},
};

static void store(void* buf, uint32_t index, uint32_t bytes, uint32_t value) {
  uint8_t* p = (uint8_t*)buf + (size_t)index * bytes;
  if (bytes == 1) {
    *p = (uint8_t)value;
  } else if (bytes == 2) {
    uint16_t v = (uint16_t)value;
    memcpy(p, &v, 2);
  } else {
    memcpy(p, &value, 4);
  }
}

static uint32_t load(const void* buf, uint32_t index, uint32_t bytes) {
  const uint8_t* p = (const uint8_t*)buf + (size_t)index * bytes;
  if (bytes == 1) return *p;
  if (bytes == 2) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
  }
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

static void test_pixel_bytes(void) {
  for (size_t i = 0; i < sizeof(k_formats) / sizeof(k_formats[0]); ++i)
    SAB_CHECK(sab_dd_pixel_bytes(k_formats[i].format) == k_formats[i].bytes);
  SAB_CHECK(sab_dd_pixel_bytes(SAB_FMT_UNKNOWN) == 0);
}

static void test_roundtrip(void) {
  const uint32_t w = 8, h = 1;
  uint8_t src[8 * 4];
  uint8_t rgba[8 * 4];
  uint8_t back[8 * 4];
  for (size_t f = 0; f < sizeof(k_formats) / sizeof(k_formats[0]); ++f) {
    uint32_t bytes = k_formats[f].bytes;
    memset(src, 0, sizeof(src));
    for (uint32_t i = 0; i < w; ++i) store(src, i, bytes, k_formats[f].values[i]);
    memset(rgba, 0, sizeof(rgba));
    memset(back, 0, sizeof(back));
    sab_dd_convert_to_rgba(src, w * bytes, w, h, k_formats[f].format, false, 0, NULL,
                           rgba);
    sab_dd_convert_from_rgba(rgba, w, h, k_formats[f].format, NULL, back, w * bytes);
    for (uint32_t i = 0; i < w; ++i) {
      uint32_t a = load(src, i, bytes), b = load(back, i, bytes);
      if (a != b)
        sab_fatal("%s round trip pixel %u: 0x%x != 0x%x", k_formats[f].name, i, a, b);
    }
  }
}

static void test_color_key(void) {
  const uint32_t w = 8;
  uint8_t src[8 * 4];
  uint8_t rgba[8 * 4];
  for (size_t f = 0; f < sizeof(k_formats) / sizeof(k_formats[0]); ++f) {
    uint32_t bytes = k_formats[f].bytes;
    if (bytes == 2 && k_formats[f].format == SAB_FMT_ARGB1555) continue;
    memset(src, 0, sizeof(src));
    for (uint32_t i = 0; i < w; ++i) store(src, i, bytes, k_formats[f].values[i]);
    uint32_t key = k_formats[f].values[0];
    uint32_t other = k_formats[f].values[1];
    if (other == key) continue;
    memset(rgba, 0xCC, sizeof(rgba));
    sab_dd_convert_to_rgba(src, w * bytes, w, 1, k_formats[f].format, true, key, NULL,
                           rgba);
    if (rgba[3] != 0)
      sab_fatal("%s color keyed pixel alpha is %u", k_formats[f].name, rgba[3]);
    if (rgba[4 * 1 + 3] == 0)
      sab_fatal("%s non-keyed pixel became transparent", k_formats[f].name);
  }
}

static void test_palette(void) {
  uint32_t palette[256];
  sab_dd_default_palette(palette);
  for (uint32_t i = 0; i < 256; ++i) {
    SAB_CHECK((palette[i] >> 24) == 0xFF);
    SAB_CHECK(((palette[i] >> 16) & 0xFF) == i);
    SAB_CHECK(((palette[i] >> 8) & 0xFF) == i);
    SAB_CHECK((palette[i] & 0xFF) == i);
  }
  uint8_t src[4] = {0, 1, 128, 255};
  uint8_t rgba[16], back[4];
  sab_dd_convert_to_rgba(src, 4, 4, 1, SAB_FMT_PAL8, false, 0, palette, rgba);
  sab_dd_convert_from_rgba(rgba, 4, 1, SAB_FMT_PAL8, palette, back, 4);
  SAB_CHECK(memcmp(src, back, 4) == 0);
}

static void test_format_mapping(void) {
  struct {
    enum sab_pixel_format format;
    uint32_t bpp, r, g, b, a;
  } table[] = {
      {SAB_FMT_RGB565, 16, 0xF800, 0x07E0, 0x001F, 0},
      {SAB_FMT_XRGB1555, 16, 0x7C00, 0x03E0, 0x001F, 0},
      {SAB_FMT_ARGB1555, 16, 0x7C00, 0x03E0, 0x001F, 0x8000},
      {SAB_FMT_ARGB4444, 16, 0x0F00, 0x00F0, 0x000F, 0xF000},
      {SAB_FMT_XRGB8888, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0},
      {SAB_FMT_ARGB8888, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000},
      {SAB_FMT_PAL8, 8, 0, 0, 0, 0},
      {SAB_FMT_Z16, 16, 0, 0, 0, 0},
      {SAB_FMT_Z24S8, 24, 0, 0, 0, 0},
      {SAB_FMT_Z32, 32, 0, 0, 0, 0},
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
    struct sab_dd_pixelformat pf;
    SAB_CHECK(sab_dd_format_to_ddpf(table[i].format, 0, &pf));
    SAB_CHECK(pf.dwSize == 32);
    SAB_CHECK(pf.dwRGBBitCount == table[i].bpp);
    SAB_CHECK(pf.dwRBitMask == table[i].r);
    SAB_CHECK(pf.dwGBitMask == table[i].g);
    SAB_CHECK(pf.dwBBitMask == table[i].b);
    SAB_CHECK(pf.dwRGBAlphaBitMask == table[i].a);
    SAB_CHECK(sab_dd_format_from_ddpf(&pf) == table[i].format);
  }
}

int main(void) {
  test_pixel_bytes();
  test_roundtrip();
  test_color_key();
  test_palette();
  test_format_mapping();
  printf("test_convert: all checks passed\n");
  return 0;
}
