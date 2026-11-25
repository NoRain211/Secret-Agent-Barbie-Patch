# user32 / GDI32 contract notes and requests

No change to `runtime/include/sab/guest.h`, `gfx.h` or `testsupport.h` is
needed for this module. `sab_register_user32(void)`, `sab_main_window()`,
`sab_main_hwnd()` and `sab_pump_events()` are implemented as declared.

## 1. Weak `sab_input_handle_event` (temporary)

`gfx.h` declares `sab_input_handle_event(const SDL_Event*)` as dinput's
responsibility. Until dinput lands, `runtime/user32/queue.c` provides:

```c
__attribute__((weak)) void sab_input_handle_event(const SDL_Event* event) { (void)event; }
```

A strong definition from `sab_dinput` overrides it at link time. Remove the
weak definition here once dinput is merged if preferred; the module keeps
building either way.

## 2. GDI text API for ddraw (requested)

`IDirectDrawSurface7::GetDC` is implemented by ddraw, but the game's text is
drawn with GDI into a DIB section. To let ddraw draw the same text directly
into a surface's CPU pixels, this module exposes:

`runtime/user32/sab_gdi.h` (exact contents matter; reproduced here for the
integrator):

```c
enum sab_gdi_format { SAB_GDI_FMT_16 = 16, SAB_GDI_FMT_24 = 24, SAB_GDI_FMT_32 = 32 };
enum sab_gdi_bk_mode { SAB_GDI_BK_TRANSPARENT = 1, SAB_GDI_BK_OPAQUE = 2 };

struct sab_gdi_text_params {
  void* pixels;        /* top-left pixel of the buffer */
  uint32_t pitch;      /* bytes per row */
  int width, height;   /* buffer size in pixels */
  int format;          /* enum sab_gdi_format */
  bool top_down;       /* true when row 0 is the top row */
  uint32_t red_mask, green_mask, blue_mask; /* 16 bpp; 0 = RGB565 */
  int x, y;            /* GDI TextOut coordinates: y is the cell top */
  const uint16_t* text;/* UTF-16 code units */
  int length;          /* code units, negative = NUL-terminated */
  uint32_t color;      /* COLORREF 0x00BBGGRR */
  int bk_mode;         /* enum sab_gdi_bk_mode */
  uint32_t bk_color;   /* COLORREF */
};

uint32_t sab_gdi_font_create(int height, int weight, bool italic,
                             bool underline, bool strikeout, const char* face);
void sab_gdi_font_destroy(uint32_t font);
bool sab_gdi_font_valid(uint32_t font);
bool sab_gdi_font_logfont(uint32_t font, void* out60);
bool sab_gdi_font_metrics(uint32_t font, int* ascent, int* descent, int* height);
bool sab_gdi_text_out(uint32_t font, const struct sab_gdi_text_params* params);
bool sab_gdi_text_extent(uint32_t font, const uint16_t* text, int length,
                         int* width, int* height);
```

Font handles live in the GDI `HFONT` handle space, so an `HFONT` returned by
`CreateFontA` can be passed straight in. 24 bpp means B,G,R; 32 bpp means
B,G,R,X with X written as 0xFF; 16 bpp packs with the supplied masks (five
bits per channel RGB565 when all masks are zero).

**Request:** either (a) let ddraw `#include "../user32/sab_gdi.h"` and link
`sab_user32`, which is enough with the current CMake include directory, or
(b) promote the header to `runtime/include/sab/gdi.h` and move the block
above there. Option (a) needs no edits outside this module.

## 3. PE resource lookup for LoadImageA

`LoadImageA(..., LR_LOADFROMFILE | LR_CREATEDDIBSECTION)` is implemented by
reading a BMP file. `LoadImageA` without `LR_LOADFROMFILE` finds RT_BITMAP
resources by walking the loaded PE image in guest memory at the fixed image
base `0x00400000` (DESIGN.md). If the core ever supports a different image
base or a relocated image, it should expose the base VA (for example
`uint32_t sab_image_base(void)`), and this module will use it.
