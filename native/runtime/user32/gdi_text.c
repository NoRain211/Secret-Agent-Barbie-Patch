/* GDI text engine: TrueType rasterisation with stb_truetype.
 *
 * The font files are loaded from the system at runtime (DejaVu Sans first,
 * then Liberation Sans, then FreeSans); nothing is vendored except the
 * rasteriser, whose notice is in THIRD_PARTY_NOTICES-stb.txt. When no font
 * file can be read (minimal CI images), a small block fallback keeps text
 * non-empty so GDI clients still see output. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wcast-qual"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#pragma GCC diagnostic pop

#include "sab_gdi.h"
#include "win32.h"

#define SAB_FONT_VARIANTS 4
#define SAB_FONT_BOLD 1
#define SAB_FONT_ITALIC 2

struct font_face {
  int state; /* 0 = untried, 1 = failed, 2 = loaded */
  unsigned char* data;
  size_t size;
  stbtt_fontinfo info;
};

static struct font_face g_faces[SAB_FONT_VARIANTS];

static const char* const g_font_paths[SAB_FONT_VARIANTS][3] = {
    {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
     "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
     "/usr/share/fonts/truetype/freefont/FreeSans.ttf"},
    {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
     "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
     "/usr/share/fonts/truetype/freefont/FreeSansBold.ttf"},
    {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Oblique.ttf",
     "/usr/share/fonts/truetype/liberation/LiberationSans-Italic.ttf",
     "/usr/share/fonts/truetype/freefont/FreeSansOblique.ttf"},
    {"/usr/share/fonts/truetype/dejavu/DejaVuSans-BoldOblique.ttf",
     "/usr/share/fonts/truetype/liberation/LiberationSans-BoldItalic.ttf",
     "/usr/share/fonts/truetype/freefont/FreeSansBoldOblique.ttf"},
};

struct gdi_font {
  bool used;
  uint32_t handle;
  int face_index;
  int height;
  int weight;
  bool italic;
  bool underline;
  bool strikeout;
  char face_name[32];
  stbtt_fontinfo* info;
  float scale;
  int ascent;
  int descent;
  int cell;
};

static struct gdi_font g_fonts[SAB_MAX_FONTS];

/* ── Font file loading ─────────────────────────────────────────────────── */
static bool read_file(const char* path, unsigned char** data, size_t* size) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return false;
  }
  long n = ftell(f);
  if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    return false;
  }
  unsigned char* buf = malloc((size_t)n);
  if (!buf) {
    fclose(f);
    return false;
  }
  size_t got = fread(buf, 1, (size_t)n, f);
  fclose(f);
  if (got != (size_t)n) {
    free(buf);
    return false;
  }
  *data = buf;
  *size = got;
  return true;
}

static struct font_face* load_face(int variant) {
  if (variant < 0 || variant >= SAB_FONT_VARIANTS) variant = 0;
  struct font_face* face = &g_faces[variant];
  if (face->state) return face->state == 2 ? face : NULL;
  face->state = 1;

  const char* env_font = getenv("SAB_FONT");
  char paths[4][512];
  const char* candidates[4];
  int count = 0;
  if (env_font && env_font[0]) {
    snprintf(paths[0], sizeof(paths[0]), "%s", env_font);
    candidates[count++] = paths[0];
  }
  for (int i = 0; i < 3; ++i) {
    snprintf(paths[count], sizeof(paths[0]), "%s", g_font_paths[variant][i]);
    candidates[count] = paths[count];
    ++count;
  }

  for (int i = 0; i < count; ++i) {
    if (!read_file(candidates[i], &face->data, &face->size)) continue;
    int offset = stbtt_GetFontOffsetForIndex(face->data, 0);
    if (offset >= 0 && stbtt_InitFont(&face->info, face->data, offset)) {
      face->state = 2;
      return face;
    }
    free(face->data);
    face->data = NULL;
  }
  return NULL;
}

/* ── Handles ───────────────────────────────────────────────────────────── */
static struct gdi_font* font_from_handle(uint32_t handle) {
  if (handle < HFONT_FIRST || handle >= HFONT_FIRST + SAB_MAX_FONTS) return NULL;
  struct gdi_font* f = &g_fonts[handle - HFONT_FIRST];
  return (f->used && f->handle == handle) ? f : NULL;
}

bool sab_gdi_font_valid(uint32_t font) { return font_from_handle(font) != NULL; }

uint32_t sab_gdi_font_create(int height, int weight, bool italic, bool underline,
                             bool strikeout, const char* face) {
  int slot = -1;
  for (int i = 0; i < SAB_MAX_FONTS; ++i) {
    if (!g_fonts[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) return 0;

  struct gdi_font* f = &g_fonts[slot];
  memset(f, 0, sizeof(*f));
  f->used = true;
  f->handle = HFONT_FIRST + (uint32_t)slot;
  if (height == 0) height = 12;
  f->height = height;
  f->weight = weight;
  f->italic = italic;
  f->underline = underline;
  f->strikeout = strikeout;
  if (face && face[0]) {
    size_t n = strlen(face);
    if (n > 31) n = 31;
    memcpy(f->face_name, face, n);
  }

  int variant = (weight >= 600 ? SAB_FONT_BOLD : 0) | (italic ? SAB_FONT_ITALIC : 0);
  f->face_index = variant;
  struct font_face* font_face = load_face(variant);
  if (!font_face) font_face = load_face(0);

  if (font_face) {
    f->info = &font_face->info;
    int a = 0, d = 0, gap = 0;
    stbtt_GetFontVMetrics(f->info, &a, &d, &gap);
    (void)gap;
    if (height < 0) {
      f->scale = stbtt_ScaleForMappingEmToPixels(f->info, (float)(-height));
    } else {
      f->scale = stbtt_ScaleForPixelHeight(f->info, (float)height);
    }
    f->ascent = (int)ceilf(f->scale * (float)a - 0.001f);
    f->descent = (int)ceilf(f->scale * (float)(-d) - 0.001f);
    if (f->ascent < 1) f->ascent = 1;
    if (f->descent < 0) f->descent = 0;
    f->cell = f->ascent + f->descent;
    if (f->cell < 1) f->cell = height < 0 ? -height : height;
  } else {
    static bool warned;
    if (!warned) {
      sab_log("gdi: no TrueType font found; using a plain block fallback");
      warned = true;
    }
    int h = height < 0 ? -height : height;
    if (h < 1) h = 12;
    f->ascent = (h * 3) / 4;
    f->descent = h - f->ascent;
    f->cell = h;
  }
  return f->handle;
}

void sab_gdi_font_destroy(uint32_t font) {
  struct gdi_font* f = font_from_handle(font);
  if (f) f->used = false;
}

bool sab_gdi_font_logfont(uint32_t font, void* out) {
  struct gdi_font* f = font_from_handle(font);
  if (!f || !out) return false;
  LOGFONTA32 lf;
  memset(&lf, 0, sizeof(lf));
  lf.lfHeight = f->height;
  lf.lfWeight = f->weight;
  lf.lfItalic = f->italic ? 1 : 0;
  lf.lfUnderline = f->underline ? 1 : 0;
  lf.lfStrikeOut = f->strikeout ? 1 : 0;
  lf.lfCharSet = 1; /* DEFAULT_CHARSET */
  lf.lfQuality = 4; /* ANTIALIASED_QUALITY */
  memcpy(lf.lfFaceName, f->face_name, 31);
  memcpy(out, &lf, sizeof(lf));
  return true;
}

bool sab_gdi_font_metrics(uint32_t font, int* ascent, int* descent, int* height) {
  struct gdi_font* f = font_from_handle(font);
  if (!f) return false;
  if (ascent) *ascent = f->ascent;
  if (descent) *descent = f->descent;
  if (height) *height = f->cell;
  return true;
}

/* ── Pixel target ──────────────────────────────────────────────────────── */
struct target {
  uint8_t* base;
  uint32_t pitch;
  int width;
  int height;
  int bpp;
  bool top_down;
  uint32_t red_mask, green_mask, blue_mask;
};

static int mask_shift(uint32_t m) {
  int s = 0;
  if (!m) return 0;
  while (!(m & 1)) {
    m >>= 1;
    ++s;
  }
  return s;
}

static int mask_bits(uint32_t m) {
  int n = 0;
  while (m) {
    n += (int)(m & 1u);
    m >>= 1;
  }
  return n;
}

static uint32_t mask_value(uint8_t channel, uint32_t mask) {
  int bits = mask_bits(mask);
  if (!bits) return 0;
  uint32_t max = (1u << bits) - 1u;
  uint32_t v = ((uint32_t)channel * max + 127u) / 255u;
  return (v & max) << mask_shift(mask);
}

static uint8_t mask_channel(uint32_t pixel, uint32_t mask) {
  int bits = mask_bits(mask);
  if (!bits) return 0;
  uint32_t max = (1u << bits) - 1u;
  uint32_t v = (pixel & mask) >> mask_shift(mask);
  return (uint8_t)((v * 255u + max / 2) / max);
}

static uint32_t pack_color(const struct target* t, uint32_t colorref) {
  uint8_t r = (uint8_t)(colorref & 0xFF);
  uint8_t g = (uint8_t)((colorref >> 8) & 0xFF);
  uint8_t b = (uint8_t)((colorref >> 16) & 0xFF);
  switch (t->bpp) {
    case 16: {
      uint32_t rm = t->red_mask ? t->red_mask : 0xF800u;
      uint32_t gm = t->green_mask ? t->green_mask : 0x07E0u;
      uint32_t bm = t->blue_mask ? t->blue_mask : 0x001Fu;
      return mask_value(r, rm) | mask_value(g, gm) | mask_value(b, bm);
    }
    case 24:
      return ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
    default:
      return ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
  }
}

static uint8_t* pixel_at(const struct target* t, int x, int y) {
  if (x < 0 || y < 0 || x >= t->width || y >= t->height) return NULL;
  int row = t->top_down ? y : t->height - 1 - y;
  return t->base + (size_t)row * t->pitch + (size_t)x * (size_t)(t->bpp / 8);
}

static void write_pixel(const struct target* t, int x, int y, uint32_t value) {
  uint8_t* p = pixel_at(t, x, y);
  if (!p) return;
  if (t->bpp == 16) {
    memcpy(p, &value, 2);
  } else if (t->bpp == 24) {
    p[0] = (uint8_t)(value & 0xFF);
    p[1] = (uint8_t)((value >> 8) & 0xFF);
    p[2] = (uint8_t)((value >> 16) & 0xFF);
  } else {
    p[0] = (uint8_t)(value & 0xFF);
    p[1] = (uint8_t)((value >> 8) & 0xFF);
    p[2] = (uint8_t)((value >> 16) & 0xFF);
    p[3] = 0xFF;
  }
}

static uint32_t read_pixel(const struct target* t, int x, int y) {
  uint8_t* p = pixel_at(t, x, y);
  if (!p) return 0;
  if (t->bpp == 16) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
  }
  if (t->bpp == 24) return ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
  return ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static void blend_pixel(const struct target* t, int x, int y, uint32_t color,
                        unsigned coverage) {
  if (!coverage) return;
  if (coverage >= 255) {
    write_pixel(t, x, y, color);
    return;
  }
  uint8_t* p = pixel_at(t, x, y);
  if (!p) return;
  uint32_t dst = read_pixel(t, x, y);
  uint8_t sr = (uint8_t)(color & 0xFF), sg = (uint8_t)((color >> 8) & 0xFF);
  uint8_t sb = (uint8_t)((color >> 16) & 0xFF);
  uint8_t dr, dg, db;
  if (t->bpp == 16) {
    uint32_t rm = t->red_mask ? t->red_mask : 0xF800u;
    uint32_t gm = t->green_mask ? t->green_mask : 0x07E0u;
    uint32_t bm = t->blue_mask ? t->blue_mask : 0x001Fu;
    /* `color` is already packed into the 16-bit format, not a COLORREF. */
    sr = mask_channel(color, rm);
    sg = mask_channel(color, gm);
    sb = mask_channel(color, bm);
    dr = mask_channel(dst, rm);
    dg = mask_channel(dst, gm);
    db = mask_channel(dst, bm);
    uint8_t r = (uint8_t)((sr * coverage + dr * (255 - coverage)) / 255);
    uint8_t g = (uint8_t)((sg * coverage + dg * (255 - coverage)) / 255);
    uint8_t b = (uint8_t)((sb * coverage + db * (255 - coverage)) / 255);
    write_pixel(t, x, y, pack_color(t, ((uint32_t)b << 16) | ((uint32_t)g << 8) | r));
    return;
  }
  dr = (uint8_t)(dst & 0xFF);
  dg = (uint8_t)((dst >> 8) & 0xFF);
  db = (uint8_t)((dst >> 16) & 0xFF);
  uint8_t r = (uint8_t)((sr * coverage + dr * (255 - coverage)) / 255);
  uint8_t g = (uint8_t)((sg * coverage + dg * (255 - coverage)) / 255);
  uint8_t b = (uint8_t)((sb * coverage + db * (255 - coverage)) / 255);
  write_pixel(t, x, y, ((uint32_t)b << 16) | ((uint32_t)g << 8) | r);
}

static void fill_rect(const struct target* t, int x, int y, int w, int h,
                      uint32_t color) {
  if (w <= 0 || h <= 0) return;
  for (int row = 0; row < h; ++row) {
    for (int col = 0; col < w; ++col) {
      write_pixel(t, x + col, y + row, color);
    }
  }
}

/* ── UTF-16 ────────────────────────────────────────────────────────────── */
static uint32_t next_codepoint(const uint16_t* text, int length, int* index) {
  uint32_t cp = text[*index];
  if (cp >= 0xD800 && cp <= 0xDBFF && *index + 1 < length) {
    uint32_t lo = text[*index + 1];
    if (lo >= 0xDC00 && lo <= 0xDFFF) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
      ++*index;
    }
  }
  ++*index;
  return cp;
}

static int text_length(const uint16_t* text, int length) {
  if (length >= 0) return length;
  int n = 0;
  while (text[n]) ++n;
  return n;
}

/* Advances are rounded once per code point and reused by TextOutW and
 * GetTextExtentPoint32W so both report exactly the same width. */
static int glyph_advance(const struct gdi_font* f, uint32_t cp) {
  if (!f->info) {
    int h = f->cell / 2;
    return h > 0 ? h : 1;
  }
  int advance = 0, lsb = 0;
  stbtt_GetCodepointHMetrics(f->info, (int)cp, &advance, &lsb);
  (void)lsb;
  int px = (int)lroundf(f->scale * (float)advance);
  return px > 0 ? px : 0;
}

bool sab_gdi_text_extent(uint32_t font, const uint16_t* text, int length,
                         int* width, int* height) {
  struct gdi_font* f = font_from_handle(font);
  if (!f || !text) return false;
  int n = text_length(text, length);
  int total = 0;
  int i = 0;
  while (i < n) {
    uint32_t cp = next_codepoint(text, n, &i);
    total += glyph_advance(f, cp);
  }
  if (width) *width = total;
  if (height) *height = f->cell;
  return true;
}

/* ── Rendering ─────────────────────────────────────────────────────────── */
static void draw_block_fallback(const struct target* t, const struct gdi_font* f,
                                int pen_x, int top, int advance, uint32_t color) {
  int mid = top + f->ascent / 2;
  int stroke = f->cell >= 12 ? 2 : 1;
  fill_rect(t, pen_x + 1, top + f->cell / 4, stroke, f->cell / 2, color);
  fill_rect(t, pen_x + 1, mid, advance > 3 ? advance - 2 : 1, stroke, color);
}

bool sab_gdi_text_out(uint32_t font, const struct sab_gdi_text_params* p) {
  struct gdi_font* f = font_from_handle(font);
  if (!f || !p || !p->pixels || !p->text) return false;
  if (p->format != 16 && p->format != 24 && p->format != 32) return false;
  if (p->width <= 0 || p->height <= 0 || p->pitch == 0) return false;

  struct target t;
  memset(&t, 0, sizeof(t));
  t.base = p->pixels;
  t.pitch = p->pitch;
  t.width = p->width;
  t.height = p->height;
  t.bpp = p->format;
  t.top_down = p->top_down;
  t.red_mask = p->red_mask;
  t.green_mask = p->green_mask;
  t.blue_mask = p->blue_mask;

  uint32_t color = pack_color(&t, p->color);
  uint32_t bk = pack_color(&t, p->bk_color);
  bool opaque = p->bk_mode == SAB_GDI_BK_OPAQUE;
  int n = text_length(p->text, p->length);
  int pen_x = p->x;
  int top = p->y;
  int baseline = top + f->ascent;

  int i = 0;
  while (i < n) {
    uint32_t cp = next_codepoint(p->text, n, &i);
    int advance = glyph_advance(f, cp);
    if (opaque && advance > 0) fill_rect(&t, pen_x, top, advance, f->cell, bk);

    if (!f->info) {
      draw_block_fallback(&t, f, pen_x, top, advance, color);
    } else if (cp != ' ') {
      int gw = 0, gh = 0, xoff = 0, yoff = 0;
      unsigned char* bitmap = stbtt_GetCodepointBitmapSubpixel(
          f->info, f->scale, f->scale, 0.0f, 0.0f, (int)cp, &gw, &gh, &xoff, &yoff);
      if (bitmap) {
        int gx = pen_x + xoff;
        int gy = baseline + yoff;
        for (int row = 0; row < gh; ++row) {
          for (int col = 0; col < gw; ++col) {
            unsigned coverage = bitmap[row * gw + col];
            blend_pixel(&t, gx + col, gy + row, color, coverage);
          }
        }
        stbtt_FreeBitmap(bitmap, NULL);
      }
    }

    if (f->underline && advance > 0) {
      fill_rect(&t, pen_x, baseline + 1, advance, 1, color);
    }
    if (f->strikeout && advance > 0) {
      fill_rect(&t, pen_x, baseline - f->cell / 3, advance, 1, color);
    }
    pen_x += advance;
  }
  return true;
}
