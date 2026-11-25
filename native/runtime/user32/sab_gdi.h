/* Internal GDI text API, owned by runtime/user32.
 *
 * ddraw owns IDirectDrawSurface7::GetDC and d3d owns rendering, but the game's
 * only text path is GDI TextOutW into a DIB section. ddraw can use this small
 * API to draw the same text directly into a surface's CPU pixel buffer without
 * going through a DC. See CONTRACT_REQUESTS.md for the proposal to expose it
 * to ddraw after integration.
 *
 * Pixel formats:
 *   16  - one 16-bit word per pixel, packed with the supplied masks
 *         (pass all three as 0 for the GDI 16-bpp default, X1R5G5B5)
 *   24  - B, G, R bytes (BI_RGB)
 *   32  - B, G, R, X bytes (BI_RGB); the unused byte is written as 0xFF
 *
 * Coordinates are top-left based in the logical 640x480 space, matching
 * GDI's TextOut: the top of `y` is the top of the character cell and the
 * baseline sits at y + ascent.
 */
#ifndef SAB_GDI_H
#define SAB_GDI_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum sab_gdi_format {
  SAB_GDI_FMT_16 = 16,
  SAB_GDI_FMT_24 = 24,
  SAB_GDI_FMT_32 = 32,
};

enum sab_gdi_bk_mode {
  SAB_GDI_BK_TRANSPARENT = 1,
  SAB_GDI_BK_OPAQUE = 2,
};

struct sab_gdi_text_params {
  void* pixels;      /* first byte of the top-left pixel of the buffer */
  uint32_t pitch;    /* bytes per row */
  int width;         /* buffer width in pixels */
  int height;        /* buffer height in pixels */
  int format;        /* enum sab_gdi_format */
  bool top_down;     /* true when row 0 is the top row */
  uint32_t red_mask;   /* 16 bpp only */
  uint32_t green_mask; /* 16 bpp only */
  uint32_t blue_mask;  /* 16 bpp only */
  int x;             /* pen position, logical pixels */
  int y;
  const uint16_t* text; /* UTF-16LE code units */
  int length;           /* code units; negative means NUL-terminated */
  uint32_t color;       /* COLORREF: 0x00BBGGRR */
  int bk_mode;          /* enum sab_gdi_bk_mode */
  uint32_t bk_color;    /* COLORREF */
};

/* Creates a GDI font handle (same handle space as HFONT). height follows
 * CreateFontA semantics: > 0 is a cell height, < 0 is an em height. */
uint32_t sab_gdi_font_create(int height, int weight, bool italic, bool underline,
                             bool strikeout, const char* face);
void sab_gdi_font_destroy(uint32_t font);
bool sab_gdi_font_valid(uint32_t font);
/* Fills a 32-bit LOGFONTA (60 bytes) for GetObjectA. */
bool sab_gdi_font_logfont(uint32_t font, void* out60);
bool sab_gdi_font_metrics(uint32_t font, int* ascent, int* descent, int* height);

bool sab_gdi_text_out(uint32_t font, const struct sab_gdi_text_params* params);
bool sab_gdi_text_extent(uint32_t font, const uint16_t* text, int length,
                         int* width, int* height);

#ifdef __cplusplus
}
#endif
#endif
