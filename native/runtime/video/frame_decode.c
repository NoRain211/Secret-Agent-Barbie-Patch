#include "frame_decode.h"

#include <string.h>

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

static uint8_t scale5(uint32_t v) { return (uint8_t)((v * 255u) / 31u); }

static bool decode_dib(const avi_file* avi, uint8_t* rgba,
                       const uint8_t* data, uint32_t size) {
  const avi_stream* v = &avi->video;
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
  for (uint32_t y = 0; y < v->height; ++y) {
    uint32_t sy = v->top_down ? y : (v->height - 1u - y);
    if (sy >= rows) {
      memset(rgba + (size_t)y * v->width * 4, 0, (size_t)v->width * 4);
      for (uint32_t x = 0; x < v->width; ++x)
        rgba[((size_t)y * v->width + x) * 4 + 3] = 255;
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
      rgba[o + 0] = r;
      rgba[o + 1] = g;
      rgba[o + 2] = b;
      rgba[o + 3] = 255;
    }
  }
  return true;
}

bool video_decode_frame(const avi_file* avi, cinepak_decoder* cinepak,
                        uint8_t* rgba, const uint8_t* data, uint32_t size) {
  if (!avi || !rgba || !data || size == 0) return false;
  if (cinepak) return cinepak_decode_frame(cinepak, data, size);
  return decode_dib(avi, rgba, data, size);
}
