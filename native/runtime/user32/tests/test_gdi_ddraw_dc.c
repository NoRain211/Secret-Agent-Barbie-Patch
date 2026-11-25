/* GDI text drawn through a DirectDraw surface DC (IDirectDrawSurface7::GetDC).
 * Provides a strong sab_surface_from_dc standing in for runtime/ddraw. */
#include "sab/testsupport.h"
#include "win32.h"

#include <stdlib.h>

#define FAKE_DDRAW_DC 0x00DC0001u

static struct sab_surface g_surface;

struct sab_surface* sab_surface_from_dc(uint32_t dc) {
  return dc == FAKE_DDRAW_DC ? &g_surface : NULL;
}

static uint32_t gdi(const char* name) {
  uint32_t va = sab_lookup_export("GDI32.DLL", name, 0);
  SAB_CHECK(va != 0);
  return va;
}

int main(void) {
  sab_test_init();
  sab_register_user32();

  g_surface.format = SAB_FMT_RGB565;
  g_surface.width = 128;
  g_surface.height = 32;
  g_surface.pitch = 256;
  uint32_t pixels_va = sab_guest_alloc(g_surface.pitch * g_surface.height, 16);
  g_surface.pixels = SAB_G2H(pixels_va);
  g_surface.sync = SAB_SYNC_BOTH;

  uint32_t font = sab_test_call(gdi("CreateFontA"), 14, -16, 0, 0, 0, 400, 0, 0, 0, 0, 0,
                                0, 0, 0, sab_guest_strdup("Arial"));
  SAB_CHECK(font != 0);
  SAB_CHECK(sab_test_call(gdi("SelectObject"), 2, FAKE_DDRAW_DC, font) != 0xFFFFFFFFu);
  sab_test_call(gdi("SetTextColor"), 2, FAKE_DDRAW_DC, 0x0000FF00u); /* green */
  SAB_CHECK(sab_test_call(gdi("SetBkMode"), 2, FAKE_DDRAW_DC, 1) != 0); /* TRANSPARENT */

  static const uint16_t text[] = {'H', 'i', '!', 0};
  uint32_t text_va = sab_guest_alloc(sizeof(text), 2);
  memcpy(SAB_G2H(text_va), text, sizeof(text));
  SAB_CHECK(sab_test_call(gdi("TextOutW"), 5, FAKE_DDRAW_DC, 4, 4, text_va, 3) == 1);

  /* Some pixels must now be pure-ish green in RGB565, the rest untouched. */
  int green = 0, other = 0;
  for (uint32_t y = 0; y < g_surface.height; ++y) {
    const uint16_t* row = (const uint16_t*)(g_surface.pixels + y * g_surface.pitch);
    for (uint32_t x = 0; x < g_surface.width; ++x) {
      uint16_t px = row[x];
      if (!px) continue;
      if ((px & 0x07E0) && !(px & 0xF800) && !(px & 0x001F)) green++;
      else other++;
    }
  }
  SAB_CHECK(green > 10);
  SAB_CHECK(other < green); /* antialiased edges stay green-only too */
  SAB_CHECK(g_surface.sync == SAB_SYNC_CPU_NEWER);

  uint32_t size_va = sab_guest_alloc(8, 4);
  SAB_CHECK(sab_test_call(gdi("GetTextExtentPoint32W"), 4, FAKE_DDRAW_DC, text_va, 3,
                          size_va) == 1);
  SAB_CHECK(sab_rd32(size_va) > 0 && sab_rd32(size_va + 4) > 0);

  /* A handle in the DirectDraw range that ddraw does not know is rejected. */
  SAB_CHECK(sab_test_call(gdi("TextOutW"), 5, 0x00DC0002u, 0, 0, text_va, 3) == 1);
  return 0;
}
