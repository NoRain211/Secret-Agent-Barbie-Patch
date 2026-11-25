#include "cinepak.h"

#include <stdlib.h>
#include <string.h>

#define CP_MAX_COORD 16384u

typedef struct {
  uint8_t p[4][3]; /* 2x2 pixels, row-major */
} cp_entry;

typedef struct {
  uint32_t x0, y0, x1, y1;
  cp_entry book[2][CINEPAK_ENTRIES]; /* 0: four-vector book, 1: one-vector book */
} cp_strip;

struct cinepak_decoder {
  uint32_t width, height;
  uint8_t* rgba;
  cp_strip* strips; /* CINEPAK_MAX_STRIPS entries */
  uint32_t strip_count;
  bool have_frame;
};

static uint32_t be16(const uint8_t* p) {
  return ((uint32_t)p[0] << 8) | p[1];
}

static uint32_t be24(const uint8_t* p) {
  return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static int clip8(int v) {
  return v < 0 ? 0 : (v > 255 ? 255 : v);
}

/* Bit reader over a Cinepak chunk.  Mask/flag words are 32-bit big-endian
 * values read on demand; bytes are consumed from the same cursor. */
typedef struct {
  const uint8_t* p;
  const uint8_t* end;
  uint32_t flag;
  int bits;
  bool ok;
} cp_reader;

static bool cp_read_bit(cp_reader* r, int* value) {
  if (!r->ok) return false;
  if (r->bits == 0) {
    if ((size_t)(r->end - r->p) < 4) {
      r->ok = false;
      return false;
    }
    r->flag = ((uint32_t)r->p[0] << 24) | ((uint32_t)r->p[1] << 16) |
              ((uint32_t)r->p[2] << 8) | r->p[3];
    r->p += 4;
    r->bits = 32;
  }
  *value = (int)((r->flag >> 31) & 1u);
  r->flag <<= 1;
  r->bits--;
  return true;
}

static bool cp_read_bytes(cp_reader* r, uint8_t* dst, size_t n) {
  if (!r->ok || (size_t)(r->end - r->p) < n) {
    r->ok = false;
    return false;
  }
  memcpy(dst, r->p, n);
  r->p += n;
  return true;
}

static bool cp_read_byte(cp_reader* r, uint8_t* out) {
  return cp_read_bytes(r, out, 1);
}

static void entry_from_yuv(cp_entry* e, const uint8_t y[4], int u, int v) {
  for (int i = 0; i < 4; ++i) {
    int yy = y[i];
    /* The format's integer conversion; division truncates toward zero. */
    e->p[i][0] = (uint8_t)clip8(yy + 2 * v);
    e->p[i][1] = (uint8_t)clip8(yy - u / 2 - v);
    e->p[i][2] = (uint8_t)clip8(yy + 2 * u);
  }
}

static void entry_from_gray(cp_entry* e, const uint8_t y[4]) {
  for (int i = 0; i < 4; ++i) {
    e->p[i][0] = y[i];
    e->p[i][1] = y[i];
    e->p[i][2] = y[i];
  }
}

/* Codebook chunk: id 0x20..0x27.  Bit 0 is a selective-update flag, bit 1
 * selects the one-vector book (0x22/0x23 variants), bit 2 selects 4-byte
 * grayscale entries instead of 6-byte YUV entries. */
static void decode_codebook(cp_strip* s, uint8_t id, const uint8_t* body,
                            size_t size) {
  int book = (id & 0x02) != 0 ? 1 : 0;
  bool selective = (id & 0x01) != 0;
  bool gray = (id & 0x04) != 0;
  size_t entry_size = gray ? 4u : 6u;
  cp_reader r = {body, body + size, 0, 0, true};

  for (int i = 0; i < CINEPAK_ENTRIES; ++i) {
    if (selective) {
      int present = 0;
      if (!cp_read_bit(&r, &present)) break;
      if (!present) continue;
    }
    if ((size_t)(r.end - r.p) < entry_size) break;
    if (gray) {
      entry_from_gray(&s->book[book][i], r.p);
    } else {
      uint8_t y[4] = {r.p[0], r.p[1], r.p[2], r.p[3]};
      entry_from_yuv(&s->book[book][i], y, (int)(int8_t)r.p[4],
                     (int)(int8_t)r.p[5]);
    }
    r.p += entry_size;
  }
}

static void put_pixel(cinepak_decoder* dec, int x, int y, const uint8_t* rgb) {
  if (x < 0 || y < 0 || (uint32_t)x >= dec->width || (uint32_t)y >= dec->height)
    return;
  size_t o = ((size_t)(uint32_t)y * dec->width + (uint32_t)x) * 4;
  dec->rgba[o + 0] = rgb[0];
  dec->rgba[o + 1] = rgb[1];
  dec->rgba[o + 2] = rgb[2];
  dec->rgba[o + 3] = 255;
}

/* One-vector blocks scale the 2x2 codebook entry up to 4x4 (each entry pixel
 * becomes a flat 2x2 square). */
static void draw_v1(cinepak_decoder* dec, int x, int y, const cp_entry* e) {
  for (int ey = 0; ey < 2; ++ey) {
    for (int ex = 0; ex < 2; ++ex) {
      const uint8_t* c = e->p[ey * 2 + ex];
      for (int dy = 0; dy < 2; ++dy)
        for (int dx = 0; dx < 2; ++dx)
          put_pixel(dec, x + ex * 2 + dx, y + ey * 2 + dy, c);
    }
  }
}

/* Four-vector blocks place four 2x2 codebook entries into the quadrants. */
static void draw_v4(cinepak_decoder* dec, int x, int y, const cp_entry* e0,
                    const cp_entry* e1, const cp_entry* e2,
                    const cp_entry* e3) {
  const cp_entry* q[4] = {e0, e1, e2, e3};
  static const int qx[4] = {0, 2, 0, 2};
  static const int qy[4] = {0, 0, 2, 2};
  for (int i = 0; i < 4; ++i) {
    for (int py = 0; py < 2; ++py) {
      for (int px = 0; px < 2; ++px) {
        put_pixel(dec, x + qx[i] + px, y + qy[i] + py,
                  q[i]->p[py * 2 + px]);
      }
    }
  }
}

/* Vector chunk: id 0x30..0x37.  Bit 0 adds a per-block skip bit (reuse the
 * previous frame's pixels).  Bits 1-2 select mixed (0), one-vector only (1),
 * or four-vector only (2). */
static void decode_vectors(cinepak_decoder* dec, cp_strip* s, uint8_t id,
                           const uint8_t* body, size_t size) {
  bool has_skip = (id & 0x01) != 0;
  unsigned mode = (unsigned)(id >> 1) & 3u;
  if (mode == 3) return; /* undefined */
  cp_reader r = {body, body + size, 0, 0, true};

  for (int y = (int)s->y0; y < (int)s->y1; y += 4) {
    for (int x = (int)s->x0; x < (int)s->x1; x += 4) {
      if (has_skip) {
        int coded = 0;
        if (!cp_read_bit(&r, &coded)) return;
        if (!coded) continue;
      }
      bool four = (mode == 2);
      if (mode == 0) {
        int selector = 0;
        if (!cp_read_bit(&r, &selector)) return;
        four = selector != 0;
      }
      if (!four) {
        uint8_t index = 0;
        if (!cp_read_byte(&r, &index)) return;
        draw_v1(dec, x, y, &s->book[1][index]);
      } else {
        uint8_t index[4];
        if (!cp_read_bytes(&r, index, 4)) return;
        draw_v4(dec, x, y, &s->book[0][index[0]], &s->book[0][index[1]],
                &s->book[0][index[2]], &s->book[0][index[3]]);
      }
    }
  }
}

static void decode_strip_chunks(cinepak_decoder* dec, cp_strip* s,
                                const uint8_t* data, size_t size) {
  const uint8_t* end = data + size;
  while (data + 4 <= end) {
    uint8_t id = data[0];
    uint32_t chunk_size = be24(data + 1);
    if (chunk_size < 4) break;
    size_t body_size = chunk_size - 4;
    const uint8_t* body = data + 4;
    bool truncated = false;
    if (body_size > (size_t)(end - body)) {
      body_size = (size_t)(end - body);
      truncated = true;
    }
    if (id >= 0x20 && id <= 0x27) {
      decode_codebook(s, id, body, body_size);
    } else if (id >= 0x30 && id <= 0x37) {
      decode_vectors(dec, s, id, body, body_size);
    }
    if (truncated) break;
    data += chunk_size;
  }
}

cinepak_decoder* cinepak_create(uint32_t width, uint32_t height) {
  if (width == 0 || height == 0 || width > CP_MAX_COORD ||
      height > CP_MAX_COORD)
    return NULL;
  cinepak_decoder* dec = calloc(1, sizeof(*dec));
  if (!dec) return NULL;
  dec->width = width;
  dec->height = height;
  dec->rgba = malloc((size_t)width * height * 4);
  dec->strips = calloc(CINEPAK_MAX_STRIPS, sizeof(*dec->strips));
  if (!dec->rgba || !dec->strips) {
    cinepak_destroy(dec);
    return NULL;
  }
  memset(dec->rgba, 0, (size_t)width * height * 4);
  for (size_t i = 0; i < (size_t)width * height; ++i)
    dec->rgba[i * 4 + 3] = 255;
  return dec;
}

void cinepak_destroy(cinepak_decoder* dec) {
  if (!dec) return;
  free(dec->rgba);
  free(dec->strips);
  free(dec);
}

uint8_t* cinepak_rgba(cinepak_decoder* dec) { return dec ? dec->rgba : NULL; }
uint32_t cinepak_width(const cinepak_decoder* dec) {
  return dec ? dec->width : 0;
}
uint32_t cinepak_height(const cinepak_decoder* dec) {
  return dec ? dec->height : 0;
}
bool cinepak_have_frame(const cinepak_decoder* dec) {
  return dec && dec->have_frame;
}

void cinepak_reset(cinepak_decoder* dec) {
  if (!dec) return;
  memset(dec->strips, 0, CINEPAK_MAX_STRIPS * sizeof(*dec->strips));
  dec->strip_count = 0;
  dec->have_frame = false;
  memset(dec->rgba, 0, (size_t)dec->width * dec->height * 4);
  for (size_t i = 0; i < (size_t)dec->width * dec->height; ++i)
    dec->rgba[i * 4 + 3] = 255;
}

bool cinepak_decode_frame(cinepak_decoder* dec, const uint8_t* data,
                          size_t size) {
  if (!dec || !dec->rgba || !dec->strips || !data || size < 10) return false;
  uint8_t flags = data[0];
  uint32_t strips = be16(data + 8);
  if (strips > CINEPAK_MAX_STRIPS) strips = CINEPAK_MAX_STRIPS;
  if (strips == 0) {
    /* An empty frame repeats the previous picture. */
    return true;
  }

  size_t pos = 10;
  uint32_t previous_bottom = 0;
  bool any = false;
  dec->strip_count = strips;

  for (uint32_t i = 0; i < strips; ++i) {
    if (pos + 12 > size) break;
    const uint8_t* h = data + pos;
    uint32_t strip_size = be16(h + 2);
    if (strip_size < 12 || pos + strip_size > size) break;

    cp_strip* s = &dec->strips[i];
    uint32_t y0 = be16(h + 4);
    uint32_t x0 = be16(h + 6);
    uint32_t y1 = be16(h + 8);
    uint32_t x1 = be16(h + 10);

    /* Cinepak stores 0 in y0 and the strip height in y1 for the ordinary
     * vertically stacked layout; real coordinates are used otherwise. */
    if (y0 == 0) {
      y0 = previous_bottom;
      y1 = previous_bottom + y1;
    }
    previous_bottom = y1;

    if (i > 0 && (flags & 0x01) == 0)
      memcpy(s->book, dec->strips[i - 1].book, sizeof(s->book));

    if (x0 > x1) {
      uint32_t t = x0;
      x0 = x1;
      x1 = t;
    }
    if (y0 > y1) {
      uint32_t t = y0;
      y0 = y1;
      y1 = t;
    }
    s->x0 = x0;
    s->y0 = y0;
    s->x1 = x1 < dec->width ? x1 : dec->width;
    s->y1 = y1 < dec->height ? y1 : dec->height;

    if (s->x0 < s->x1 && s->y0 < s->y1) {
      decode_strip_chunks(dec, s, h + 12, strip_size - 12);
      any = true;
    }
    pos += strip_size;
  }

  if (any) dec->have_frame = true;
  return true;
}
