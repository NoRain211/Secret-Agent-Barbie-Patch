/* Pure pixel-format conversion for DirectDraw surfaces. No GL, no guest
 * memory: unit tested directly by tests/test_convert.c. */
#include "ddraw_internal.h"

#include <string.h>

static uint32_t read_pixel(const uint8_t* p, enum sab_pixel_format format) {
  switch (format) {
    case SAB_FMT_PAL8: return *p;
    case SAB_FMT_RGB565:
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
    case SAB_FMT_ARGB4444:
    case SAB_FMT_Z16: {
      uint16_t v;
      memcpy(&v, p, 2);
      return v;
    }
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
    case SAB_FMT_Z24S8:
    case SAB_FMT_Z32: {
      uint32_t v;
      memcpy(&v, p, 4);
      return v;
    }
    default: return 0;
  }
}

static void write_pixel(uint8_t* p, enum sab_pixel_format format, uint32_t v) {
  switch (format) {
    case SAB_FMT_PAL8: *p = (uint8_t)v; break;
    case SAB_FMT_RGB565:
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
    case SAB_FMT_ARGB4444:
    case SAB_FMT_Z16: {
      uint16_t v16 = (uint16_t)v;
      memcpy(p, &v16, 2);
      break;
    }
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
    case SAB_FMT_Z24S8:
    case SAB_FMT_Z32: memcpy(p, &v, 4); break;
    default: break;
  }
}

uint32_t sab_dd_pixel_bytes(enum sab_pixel_format format) {
  switch (format) {
    case SAB_FMT_PAL8: return 1;
    case SAB_FMT_RGB565:
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
    case SAB_FMT_ARGB4444:
    case SAB_FMT_Z16: return 2;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
    case SAB_FMT_Z24S8:
    case SAB_FMT_Z32: return 4;
    default: return 0;
  }
}

static uint32_t expand4(uint32_t v) { return v * 17u; }
static uint32_t expand5(uint32_t v) { return (v << 3) | (v >> 2); }
static uint32_t expand6(uint32_t v) { return (v << 2) | (v >> 4); }
static uint32_t reduce5(uint32_t v) { return (v * 31u + 127u) / 255u; }
static uint32_t reduce6(uint32_t v) { return (v * 63u + 127u) / 255u; }
static uint32_t reduce4(uint32_t v) { return (v * 15u + 127u) / 255u; }

void sab_dd_default_palette(uint32_t out_argb[256]) {
  for (uint32_t i = 0; i < 256; ++i) out_argb[i] = 0xFF000000u | (i * 0x00010101u);
}

void sab_dd_pixel_to_rgba(uint32_t pixel, enum sab_pixel_format format,
                          const uint32_t* palette_argb, uint8_t out[4]) {
  switch (format) {
    case SAB_FMT_RGB565:
      out[0] = (uint8_t)expand5((pixel >> 11) & 31);
      out[1] = (uint8_t)expand6((pixel >> 5) & 63);
      out[2] = (uint8_t)expand5(pixel & 31);
      out[3] = 255;
      break;
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
      out[0] = (uint8_t)expand5((pixel >> 10) & 31);
      out[1] = (uint8_t)expand5((pixel >> 5) & 31);
      out[2] = (uint8_t)expand5(pixel & 31);
      out[3] = (format == SAB_FMT_ARGB1555 && !(pixel & 0x8000u)) ? 0 : 255;
      break;
    case SAB_FMT_ARGB4444:
      out[0] = (uint8_t)expand4((pixel >> 8) & 15);
      out[1] = (uint8_t)expand4((pixel >> 4) & 15);
      out[2] = (uint8_t)expand4(pixel & 15);
      out[3] = (uint8_t)expand4((pixel >> 12) & 15);
      break;
    case SAB_FMT_XRGB8888:
      out[0] = (uint8_t)(pixel >> 16);
      out[1] = (uint8_t)(pixel >> 8);
      out[2] = (uint8_t)pixel;
      out[3] = 255;
      break;
    case SAB_FMT_ARGB8888:
      out[0] = (uint8_t)(pixel >> 16);
      out[1] = (uint8_t)(pixel >> 8);
      out[2] = (uint8_t)pixel;
      out[3] = (uint8_t)(pixel >> 24);
      break;
    case SAB_FMT_PAL8: {
      uint32_t argb = palette_argb ? palette_argb[pixel & 0xFFu]
                                   : (0xFF000000u | ((pixel & 0xFFu) * 0x00010101u));
      out[0] = (uint8_t)(argb >> 16);
      out[1] = (uint8_t)(argb >> 8);
      out[2] = (uint8_t)argb;
      out[3] = (uint8_t)(argb >> 24);
      break;
    }
    case SAB_FMT_Z16:
      /* Encode the raw depth value in R/G so a round trip is lossless. */
      out[0] = (uint8_t)pixel;
      out[1] = (uint8_t)(pixel >> 8);
      out[2] = 0;
      out[3] = 255;
      break;
    case SAB_FMT_Z24S8:
    case SAB_FMT_Z32:
      out[0] = (uint8_t)pixel;
      out[1] = (uint8_t)(pixel >> 8);
      out[2] = (uint8_t)(pixel >> 16);
      out[3] = (uint8_t)(pixel >> 24);
      break;
    default:
      out[0] = out[1] = out[2] = 0;
      out[3] = 255;
      break;
  }
}

static uint32_t nearest_palette(const uint8_t in[4], const uint32_t* palette_argb) {
  uint32_t best = 0, best_dist = UINT32_MAX;
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t argb = palette_argb ? palette_argb[i]
                                 : (0xFF000000u | (i * 0x00010101u));
    int dr = (int)((argb >> 16) & 0xFF) - in[0];
    int dg = (int)((argb >> 8) & 0xFF) - in[1];
    int db = (int)(argb & 0xFF) - in[2];
    uint32_t dist = (uint32_t)(dr * dr + dg * dg + db * db);
    if (dist < best_dist) {
      best_dist = dist;
      best = i;
      if (dist == 0) break;
    }
  }
  return best;
}

uint32_t sab_dd_rgba_to_pixel(const uint8_t in[4], enum sab_pixel_format format,
                              const uint32_t* palette_argb) {
  uint32_t r = in[0], g = in[1], b = in[2], a = in[3];
  switch (format) {
    case SAB_FMT_RGB565:
      return (reduce5(r) << 11) | (reduce6(g) << 5) | reduce5(b);
    case SAB_FMT_XRGB1555: return (reduce5(r) << 10) | (reduce5(g) << 5) | reduce5(b);
    case SAB_FMT_ARGB1555:
      return (a < 128 ? 0u : 0x8000u) | (reduce5(r) << 10) | (reduce5(g) << 5) |
             reduce5(b);
    case SAB_FMT_ARGB4444:
      return (reduce4(a) << 12) | (reduce4(r) << 8) | (reduce4(g) << 4) | reduce4(b);
    case SAB_FMT_XRGB8888: return (r << 16) | (g << 8) | b;
    case SAB_FMT_ARGB8888: return (a << 24) | (r << 16) | (g << 8) | b;
    case SAB_FMT_PAL8: return nearest_palette(in, palette_argb);
    case SAB_FMT_Z16: return (uint32_t)in[0] | ((uint32_t)in[1] << 8);
    case SAB_FMT_Z24S8:
    case SAB_FMT_Z32:
      return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
             ((uint32_t)in[3] << 24);
    default: return 0;
  }
}

void sab_dd_convert_to_rgba(const void* src, uint32_t pitch, uint32_t width,
                            uint32_t height, enum sab_pixel_format format,
                            bool has_color_key, uint32_t color_key,
                            const uint32_t* palette_argb, uint8_t* dst) {
  uint32_t bytes = sab_dd_pixel_bytes(format);
  if (bytes == 0) return;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* row = (const uint8_t*)src + (size_t)y * pitch;
    uint8_t* out = dst + (size_t)y * width * 4;
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t pixel = read_pixel(row + (size_t)x * bytes, format);
      uint8_t rgba[4];
      sab_dd_pixel_to_rgba(pixel, format, palette_argb, rgba);
      if (has_color_key && pixel == color_key) rgba[3] = 0;
      memcpy(out + (size_t)x * 4, rgba, 4);
    }
  }
}

void sab_dd_convert_from_rgba(const uint8_t* src, uint32_t width, uint32_t height,
                              enum sab_pixel_format format,
                              const uint32_t* palette_argb, void* dst, uint32_t pitch) {
  uint32_t bytes = sab_dd_pixel_bytes(format);
  if (bytes == 0) return;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* in = src + (size_t)y * width * 4;
    uint8_t* row = (uint8_t*)dst + (size_t)y * pitch;
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t pixel = sab_dd_rgba_to_pixel(in + (size_t)x * 4, format, palette_argb);
      write_pixel(row + (size_t)x * bytes, format, pixel);
    }
  }
}

enum sab_pixel_format sab_dd_format_from_ddpf(const struct sab_dd_pixelformat* ddpf) {
  if (ddpf == NULL) return SAB_FMT_UNKNOWN;
  uint32_t flags = ddpf->dwFlags;
  uint32_t bits = ddpf->dwRGBBitCount;
  uint32_t r = ddpf->dwRBitMask, g = ddpf->dwGBitMask, b = ddpf->dwBBitMask;
  uint32_t a = ddpf->dwRGBAlphaBitMask;

  if (flags & SAB_DDPF_ZBUFFER) {
    if (bits == 0) bits = 16;
    if (bits <= 16) return SAB_FMT_Z16;
    if (bits == 24) return SAB_FMT_Z24S8;
    return SAB_FMT_Z32;
  }
  if ((flags & SAB_DDPF_PALETTEINDEXED8) || bits == 8) return SAB_FMT_PAL8;
  if (bits == 16) {
    if (r == 0xF800u && g == 0x07E0u && b == 0x001Fu) return SAB_FMT_RGB565;
    if (r == 0x7C00u && g == 0x03E0u && b == 0x001Fu)
      return (a == 0x8000u || (flags & SAB_DDPF_ALPHAPIXELS)) ? SAB_FMT_ARGB1555
                                                              : SAB_FMT_XRGB1555;
    if (r == 0x0F00u && g == 0x00F0u && b == 0x000Fu) return SAB_FMT_ARGB4444;
    /* Unknown 16-bit masks: fall back on channel widths. */
    if (r >= 0x7C00u) return SAB_FMT_XRGB1555;
    return SAB_FMT_RGB565;
  }
  if (bits == 32) {
    if (a == 0xFF000000u || (flags & SAB_DDPF_ALPHAPIXELS)) return SAB_FMT_ARGB8888;
    return SAB_FMT_XRGB8888;
  }
  if (bits == 24) return SAB_FMT_XRGB8888; /* 24bpp is not used by the game */
  return SAB_FMT_UNKNOWN;
}

bool sab_dd_format_to_ddpf(enum sab_pixel_format format, uint32_t flags,
                           struct sab_dd_pixelformat* ddpf) {
  memset(ddpf, 0, sizeof(*ddpf));
  ddpf->dwSize = sizeof(*ddpf);
  ddpf->dwFlags = flags;
  switch (format) {
    case SAB_FMT_RGB565:
      ddpf->dwFlags |= SAB_DDPF_RGB;
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0xF800;
      ddpf->dwGBitMask = 0x07E0;
      ddpf->dwBBitMask = 0x001F;
      return true;
    case SAB_FMT_XRGB1555:
      ddpf->dwFlags |= SAB_DDPF_RGB;
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0x7C00;
      ddpf->dwGBitMask = 0x03E0;
      ddpf->dwBBitMask = 0x001F;
      return true;
    case SAB_FMT_ARGB1555:
      ddpf->dwFlags |= SAB_DDPF_RGB | SAB_DDPF_ALPHAPIXELS;
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0x7C00;
      ddpf->dwGBitMask = 0x03E0;
      ddpf->dwBBitMask = 0x001F;
      ddpf->dwRGBAlphaBitMask = 0x8000;
      return true;
    case SAB_FMT_ARGB4444:
      ddpf->dwFlags |= SAB_DDPF_RGB | SAB_DDPF_ALPHAPIXELS;
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0x0F00;
      ddpf->dwGBitMask = 0x00F0;
      ddpf->dwBBitMask = 0x000F;
      ddpf->dwRGBAlphaBitMask = 0xF000;
      return true;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
      ddpf->dwFlags |= SAB_DDPF_RGB;
      ddpf->dwRGBBitCount = 32;
      ddpf->dwRBitMask = 0x00FF0000;
      ddpf->dwGBitMask = 0x0000FF00;
      ddpf->dwBBitMask = 0x000000FF;
      if (format == SAB_FMT_ARGB8888) {
        ddpf->dwFlags |= SAB_DDPF_ALPHAPIXELS;
        ddpf->dwRGBAlphaBitMask = 0xFF000000;
      }
      return true;
    case SAB_FMT_PAL8:
      ddpf->dwFlags |= SAB_DDPF_PALETTEINDEXED8;
      ddpf->dwRGBBitCount = 8;
      return true;
    case SAB_FMT_Z16:
      ddpf->dwFlags |= SAB_DDPF_ZBUFFER;
      ddpf->dwRGBBitCount = 16;
      return true;
    case SAB_FMT_Z24S8:
      ddpf->dwFlags |= SAB_DDPF_ZBUFFER;
      ddpf->dwRGBBitCount = 24;
      return true;
    case SAB_FMT_Z32:
      ddpf->dwFlags |= SAB_DDPF_ZBUFFER;
      ddpf->dwRGBBitCount = 32;
      return true;
    default: return false;
  }
}
