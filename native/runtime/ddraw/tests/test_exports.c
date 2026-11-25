/* DDRAW.DLL export behaviour: DirectDrawCreateEx validation and
 * DirectDrawEnumerateA's callback, plus the logical display-mode policy. */
#include <stdio.h>
#include <string.h>

#include "ddraw_internal.h"
#include "sab/testsupport.h"

static int g_devices;
static int g_strings_ok;

static int g_ex_devices;
static uint32_t g_ex_monitor = 0xFFFFFFFFu;

static void enumerate_ex_cb(void) {
  g_ex_devices += 1;
  g_ex_monitor = ARG(4);
  g_eax = 1;
}

static void enumerate_cb(void) {
  uint32_t guid = ARG(0), desc = ARG(1), name = ARG(2), ctx = ARG(3);
  (void)ctx;
  if (guid == 0 && desc != 0 && name != 0) {
    const char* d = (const char*)SAB_G2H(desc);
    const char* n = (const char*)SAB_G2H(name);
    if (d[0] != '\0' && n[0] != '\0') g_strings_ok = 1;
  }
  g_devices += 1;
  g_eax = 1;
}

int main(void) {
  sab_test_init();
  sab_register_ddraw();

  uint32_t create_ex = sab_lookup_export("DDRAW.DLL", "DirectDrawCreateEx", 0);
  uint32_t enumerate = sab_lookup_export("DDRAW.DLL", "DirectDrawEnumerateA", 0);
  SAB_CHECK(create_ex != 0);
  SAB_CHECK(enumerate != 0);

  uint32_t iid7 = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(iid7), SAB_IID_IDirectDraw7.b, 16);
  uint32_t other_iid = sab_guest_alloc(16, 4);
  memset(SAB_G2H(other_iid), 0xAA, 16);
  uint32_t out = sab_guest_alloc(4, 4);

  /* NULL device GUID is the primary driver. */
  SAB_CHECK(sab_test_call(create_ex, 4, 0, out, iid7, 0) == SAB_DD_OK);
  uint32_t ddraw = sab_rd32(out);
  SAB_CHECK(ddraw != 0);

  /* A non-NULL GUID is not one we enumerate. */
  uint32_t guid = sab_guest_alloc(16, 4);
  /* A pointer to GUID_NULL names the primary device, as do 1 and 2. */
  SAB_CHECK(sab_test_call(create_ex, 4, guid, out, iid7, 0) == SAB_DD_OK);
  SAB_CHECK(sab_test_call(create_ex, 4, 1u, out, iid7, 0) == SAB_DD_OK);
  SAB_CHECK(sab_test_call(create_ex, 4, 2u, out, iid7, 0) == SAB_DD_OK);
  memset(SAB_G2H(guid), 0x11, 16);
  SAB_CHECK(sab_test_call(create_ex, 4, guid, out, iid7, 0) ==
            SAB_DDERR_INVALIDDIRECTDRAWGUID);

  /* Only IID_IDirectDraw7 is accepted by CreateEx. */
  SAB_CHECK(sab_test_call(create_ex, 4, 0, out, other_iid, 0) ==
            SAB_DDERR_INVALIDPARAMS);
  SAB_CHECK(sab_test_call(create_ex, 4, 0, out, iid7, 0x1234) ==
            SAB_DDERR_INVALIDPARAMS);
  SAB_CHECK(sab_test_call(create_ex, 4, 0, 0, iid7, 0) == SAB_DDERR_INVALIDPARAMS);

  /* Enumeration invokes the callback once with a display device. */
  uint32_t cb = sab_register_host_fn("test_enumerate", enumerate_cb, 4 * 4);
  SAB_CHECK(sab_test_call(enumerate, 2, cb, 0) == SAB_DD_OK);
  SAB_CHECK(g_devices == 1);
  SAB_CHECK(g_strings_ok == 1);

  /* The game finds DirectDrawEnumerateExA through GetProcAddress. */
  uint32_t enumerate_ex = sab_lookup_export("DDRAW.DLL", "DirectDrawEnumerateExA", 0);
  SAB_CHECK(enumerate_ex != 0);
  uint32_t cb_ex = sab_register_host_fn("test_enumerate_ex", enumerate_ex_cb, 5 * 4);
  uint32_t esp = g_esp;
  SAB_CHECK(sab_test_call(enumerate_ex, 3, cb_ex, 0, 7) == SAB_DD_OK);
  SAB_CHECK(g_esp == esp);
  SAB_CHECK(g_ex_devices == 1);
  SAB_CHECK(g_ex_monitor == 0);

  /* SetDisplayMode only records the logical mode. */
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_SETDISPLAYMODE, 5, 800, 600, 32, 0, 0) ==
            SAB_DD_OK);
  uint32_t w = 0, h = 0, bpp = 0;
  sab_gfx_display_mode(&w, &h, &bpp);
  SAB_CHECK(w == 800 && h == 600 && bpp == 32);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_RESTOREDISPLAYMODE, 0) == SAB_DD_OK);
  sab_gfx_display_mode(&w, &h, &bpp);
  SAB_CHECK(w == 640 && h == 480 && bpp == 16);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_SETDISPLAYMODE, 5, 640, 480, 7, 0, 0) ==
            SAB_DDERR_UNSUPPORTEDMODE);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_SETDISPLAYMODE, 5, 0, 480, 16, 0, 0) ==
            SAB_DDERR_INVALIDPARAMS);

  /* Available video memory reports a 3D-capable device. */
  uint32_t caps = sab_guest_alloc(16, 4);
  sab_wr32(caps, SAB_DDSCAPS_TEXTURE);
  uint32_t total = sab_guest_alloc(4, 4), free_mem = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_GETAVAILABLEVIDMEM, 3, caps, total,
                              free_mem) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(total) >= 64u * 1024u * 1024u);
  SAB_CHECK(sab_rd32(free_mem) > 0);

  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_RELEASE, 0) == 0);
  printf("test_exports: all checks passed\n");
  return 0;
}
