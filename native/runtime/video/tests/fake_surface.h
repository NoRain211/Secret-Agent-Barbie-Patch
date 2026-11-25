/* Test fixture: a fake IDirectDraw7 whose CreateSurface returns a guest VA
 * backed by a plain sab_surface, so the AMMultiMediaStream tests can run
 * without linking runtime/ddraw. */
#ifndef SAB_VIDEO_TEST_FAKE_SURFACE_H
#define SAB_VIDEO_TEST_FAKE_SURFACE_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sab/gfx.h"
#include "sab/testsupport.h"

#define FAKE_SURFACE_VA 0x00C0FFEEu

static struct sab_surface g_fake_surface;
static uint8_t* g_fake_surface_pixels;
static uint32_t g_fake_desc_size;
static uint32_t g_fake_desc_flags;
static uint32_t g_fake_desc_width;
static uint32_t g_fake_desc_height;
static uint32_t g_fake_desc_bitcount;
static uint32_t g_fake_create_calls;
static uint32_t g_fake_surface_lookups;

static void fake_surface_free(void) {
  free(g_fake_surface_pixels);
  g_fake_surface_pixels = NULL;
  memset(&g_fake_surface, 0, sizeof(g_fake_surface));
}

/* `w`/`h` must match what the AVI reports; the stream asks for those. */
static void fake_surface_init(uint32_t w, uint32_t h,
                              enum sab_pixel_format format) {
  fake_surface_free();
  g_fake_surface.format = format;
  g_fake_surface.width = w;
  g_fake_surface.height = h;
  g_fake_surface.pitch = w * 2;
  g_fake_surface_pixels = calloc((size_t)g_fake_surface.pitch * h, 1);
  if (!g_fake_surface_pixels) sab_fatal("fake surface allocation failed");
  g_fake_surface.pixels = g_fake_surface_pixels;
  g_fake_surface.guest_iface = FAKE_SURFACE_VA;
  g_fake_surface.sync = SAB_SYNC_BOTH;
  g_fake_create_calls = 0;
  g_fake_surface_lookups = 0;
}

static void fake_CreateSurface(void) {
  uint32_t desc = ARG(1), out = ARG(2), outer = ARG(3);
  g_fake_create_calls++;
  if (!desc || !out || outer) {
    g_eax = 0x80070057u; /* E_INVALIDARG */
    return;
  }
  g_fake_desc_size = sab_rd32(desc);
  g_fake_desc_flags = sab_rd32(desc + 4);
  g_fake_desc_height = sab_rd32(desc + 8);
  g_fake_desc_width = sab_rd32(desc + 12);
  g_fake_desc_bitcount = sab_rd32(desc + 84); /* ddpfPixelFormat.dwRGBBitCount */
  sab_wr32(out, FAKE_SURFACE_VA);
  g_eax = 0;
}

static void fake_ddraw_AddRef(void) { g_eax = 1; }
static void fake_ddraw_Release(void) { g_eax = 0; }
static void fake_ddraw_stub(void) { g_eax = 0; }

static uint32_t fake_ddraw_new(void) {
  uint32_t vtable = sab_guest_alloc(4 * 7, 4);
  /* IDirectDraw7 indices 0..5 are unused by these tests; index 6 is
   * CreateSurface.  AddRef/Release are valid so GetDirectDraw works. */
  sab_wr32(vtable + 0, sab_register_host_fn("fake_ddraw_qi", fake_ddraw_stub, 16));
  sab_wr32(vtable + 4,
           sab_register_host_fn("fake_ddraw_addref", fake_ddraw_AddRef, 4));
  sab_wr32(vtable + 8,
           sab_register_host_fn("fake_ddraw_release", fake_ddraw_Release, 4));
  for (int i = 3; i < 6; ++i)
    sab_wr32(vtable + 4 * (uint32_t)i,
             sab_register_host_fn("fake_ddraw_stub", fake_ddraw_stub, 16));
  sab_wr32(vtable + 4 * 6,
           sab_register_host_fn("fake_ddraw_createsurface", fake_CreateSurface,
                                16));
  uint32_t obj = sab_guest_alloc(8, 8);
  sab_wr32(obj, vtable);
  return obj;
}

/* Strong override for the weak default in sab_video. */
struct sab_surface* sab_surface_from_guest(uint32_t va) {
  g_fake_surface_lookups++;
  return va == FAKE_SURFACE_VA ? &g_fake_surface : NULL;
}

#endif
