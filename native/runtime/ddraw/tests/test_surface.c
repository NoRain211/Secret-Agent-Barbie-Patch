/* DirectDraw COM behaviour on CPU surfaces: creation, attached chains,
 * locking, blits, color keys, palettes, DC mapping, enumeration and the
 * IDirect3D7 hand-off. No GL required. */
#include <stdio.h>
#include <string.h>

#include "ddraw_internal.h"
#include "sab/testsupport.h"

_Static_assert(SAB_DD7_METHOD_COUNT == 30, "IDirectDraw7 vtable size");
_Static_assert(SAB_S7_METHOD_COUNT == 49, "IDirectDrawSurface7 vtable size");
_Static_assert(SAB_S7_GETLOD == 48, "IDirectDrawSurface7 GetLOD slot");
_Static_assert(SAB_S7_LOCK == 25, "IDirectDrawSurface7 Lock slot");
_Static_assert(SAB_DD7_CREATESURFACE == 6, "IDirectDraw7 CreateSurface slot");
_Static_assert(sizeof(struct sab_dd_surfacedesc2) == 124, "DDSURFACEDESC2 layout");

static uint32_t g_ddraw;

static uint32_t alloc_iid(const struct sab_dd_iid* iid) {
  uint32_t va = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(va), iid->b, 16);
  return va;
}

static uint32_t make_desc(uint32_t flags, uint32_t w, uint32_t h, uint32_t caps,
                          uint32_t back_buffers, enum sab_pixel_format format,
                          bool with_format) {
  uint32_t va = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  struct sab_dd_surfacedesc2* d = (struct sab_dd_surfacedesc2*)SAB_G2H(va);
  memset(d, 0, sizeof(*d));
  d->dwSize = sizeof(*d);
  d->dwFlags = flags;
  d->dwWidth = w;
  d->dwHeight = h;
  d->dwBackBufferCount = back_buffers;
  d->ddsCaps.dwCaps = caps;
  if (with_format) sab_dd_format_to_ddpf(format, 0, &d->ddpfPixelFormat);
  return va;
}

static uint32_t make_rect(int32_t l, int32_t t, int32_t r, int32_t b) {
  uint32_t va = sab_guest_alloc(sizeof(struct sab_dd_rect), 4);
  struct sab_dd_rect* rect = (struct sab_dd_rect*)SAB_G2H(va);
  rect->left = l;
  rect->top = t;
  rect->right = r;
  rect->bottom = b;
  return va;
}

static uint32_t make_fx(uint32_t fill) {
  uint32_t va = sab_guest_alloc(sizeof(struct sab_dd_bltfx), 4);
  struct sab_dd_bltfx* fx = (struct sab_dd_bltfx*)SAB_G2H(va);
  memset(fx, 0, sizeof(*fx));
  fx->dwSize = sizeof(*fx);
  fx->dwFillColor = fill;
  return va;
}

static uint32_t make_surface(uint32_t flags, uint32_t w, uint32_t h, uint32_t caps,
                             uint32_t back_buffers, enum sab_pixel_format format,
                             bool with_format) {
  uint32_t desc = make_desc(flags, w, h, caps, back_buffers, format, with_format);
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t hr = sab_test_com_call(g_ddraw, SAB_DD7_CREATESURFACE, 3, desc, out, 0);
  if (hr != SAB_DD_OK) sab_fatal("CreateSurface failed: 0x%08x", hr);
  uint32_t surf = sab_rd32(out);
  SAB_CHECK(surf != 0);
  return surf;
}

static uint32_t get_surface_desc(uint32_t surf, struct sab_dd_surfacedesc2* out) {
  uint32_t va = sab_guest_alloc(sizeof(*out), 4);
  uint32_t zero = 0;
  memcpy(SAB_G2H(va), &zero, 4);
  uint32_t hr = sab_test_com_call(surf, SAB_S7_GETSURFACEDESC, 1, va);
  memcpy(out, SAB_G2H(va), sizeof(*out));
  return hr;
}

static uint32_t attached(uint32_t surf, uint32_t caps) {
  uint32_t caps_va = sab_guest_alloc(16, 4);
  memset(SAB_G2H(caps_va), 0, 16);
  sab_wr32(caps_va, caps);
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t hr = sab_test_com_call(surf, SAB_S7_GETATTACHEDSURFACE, 2, caps_va, out);
  SAB_CHECK(hr == SAB_DD_OK);
  uint32_t result = sab_rd32(out);
  SAB_CHECK(result != 0);
  return result;
}

static void test_vtables(void) {
  SAB_CHECK(sab_rd32(g_ddraw) != 0);
  uint32_t vt = sab_rd32(g_ddraw);
  for (uint32_t i = 0; i < SAB_DD7_METHOD_COUNT; ++i) SAB_CHECK(sab_rd32(vt + 4 * i) != 0);

  uint32_t surf = make_surface(0, 4, 4, SAB_DDSCAPS_OFFSCREENPLAIN, 0,
                               SAB_FMT_RGB565, true);
  uint32_t svt = sab_rd32(surf);
  for (uint32_t i = 0; i < SAB_S7_METHOD_COUNT; ++i)
    SAB_CHECK(sab_rd32(svt + 4 * i) != 0);
  SAB_CHECK(sab_test_com_call(surf, SAB_S7_ISLOST, 0) == SAB_DD_OK);
  SAB_CHECK(sab_test_com_call(surf, SAB_S7_RELEASE, 0) == 0);
}

static void test_primary_chain(void) {
  uint32_t primary = make_surface(SAB_DDSD_CAPS | SAB_DDSD_BACKBUFFERCOUNT, 0, 0,
                                  SAB_DDSCAPS_PRIMARYSURFACE | SAB_DDSCAPS_FLIP |
                                      SAB_DDSCAPS_COMPLEX,
                                  1, SAB_FMT_UNKNOWN, false);
  struct sab_dd_surfacedesc2 desc;
  SAB_CHECK(get_surface_desc(primary, &desc) == SAB_DD_OK);
  SAB_CHECK(desc.dwWidth == 640 && desc.dwHeight == 480);
  SAB_CHECK(desc.ddpfPixelFormat.dwRGBBitCount == 16);
  SAB_CHECK((int32_t)desc.lPitch == 640 * 2);
  SAB_CHECK(desc.ddsCaps.dwCaps & SAB_DDSCAPS_PRIMARYSURFACE);
  SAB_CHECK(sab_ddraw_primary_va() == primary);

  struct sab_surface* ps = sab_surface_from_guest(primary);
  SAB_CHECK(ps != NULL && ps->kind == SAB_SURF_PRIMARY);
  SAB_CHECK(ps->attached_back != NULL);

  uint32_t back = attached(primary, SAB_DDSCAPS_BACKBUFFER);
  struct sab_surface* bs = sab_surface_from_guest(back);
  SAB_CHECK(bs != NULL && bs->kind == SAB_SURF_BACKBUFFER);

  uint32_t z = make_surface(SAB_DDSD_CAPS | SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT, 640,
                            480, SAB_DDSCAPS_ZBUFFER | SAB_DDSCAPS_VIDEOMEMORY, 0,
                            SAB_FMT_UNKNOWN, false);
  SAB_CHECK(sab_test_com_call(back, SAB_S7_ADDATTACHEDSURFACE, 1, z) == SAB_DD_OK);
  SAB_CHECK(attached(back, SAB_DDSCAPS_ZBUFFER) == z);
  struct sab_surface* zs = sab_surface_from_guest(z);
  SAB_CHECK(zs != NULL && zs->format == SAB_FMT_Z16);

  /* Lock the back buffer, write through the returned guest pointer and make
   * sure the pixels are visible on the host copy. */
  uint32_t lock_desc = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  sab_wr32(lock_desc, sizeof(struct sab_dd_surfacedesc2));
  SAB_CHECK(sab_test_com_call(back, SAB_S7_LOCK, 4, 0, lock_desc, SAB_DDLOCK_WAIT,
                              0) == SAB_DD_OK);
  struct sab_dd_surfacedesc2* ld =
      (struct sab_dd_surfacedesc2*)SAB_G2H(lock_desc);
  SAB_CHECK(ld->dwSize == 124);
  SAB_CHECK((int32_t)ld->lPitch == 1280);
  SAB_CHECK(ld->lpSurface != 0);
  SAB_CHECK(ld->ddpfPixelFormat.dwRGBBitCount == 16);
  uint16_t* bits = (uint16_t*)SAB_G2H(ld->lpSurface);
  for (int i = 0; i < 16; ++i) bits[i] = (uint16_t)(0x1000 + i);
  SAB_CHECK(sab_test_com_call(back, SAB_S7_UNLOCK, 1, ld->lpSurface) == SAB_DD_OK);
  SAB_CHECK(bs->pixels != NULL);
  uint16_t first;
  memcpy(&first, bs->pixels, 2);
  SAB_CHECK(first == 0x1000);

  /* Locking a sub-rectangle returns a pointer offset into the pixels. */
  uint32_t rect = make_rect(2, 3, 5, 6);
  sab_wr32(lock_desc, sizeof(struct sab_dd_surfacedesc2));
  SAB_CHECK(sab_test_com_call(back, SAB_S7_LOCK, 4, rect, lock_desc, 0, 0) ==
            SAB_DD_OK);
  SAB_CHECK(ld->lpSurface ==
            SAB_H2G(bs->pixels + 3 * bs->pitch + 2 * sab_dd_pixel_bytes(bs->format)));
  bits = (uint16_t*)SAB_G2H(ld->lpSurface);
  bits[0] = 0x4242;
  SAB_CHECK(sab_test_com_call(back, SAB_S7_UNLOCK, 1, 0) == SAB_DD_OK);
  memcpy(&first, bs->pixels + 3 * bs->pitch + 2 * 2, 2);
  SAB_CHECK(first == 0x4242);

  /* Flip copies the back buffer to the primary and presents (no-op headless). */
  uint16_t mark = 0xBEEF;
  memcpy(bs->pixels, &mark, 2);
  SAB_CHECK(sab_test_com_call(primary, SAB_S7_FLIP, 2, 0, SAB_DDFLIP_WAIT) ==
            SAB_DD_OK);
  memcpy(&first, ps->pixels, 2);
  SAB_CHECK(first == 0xBEEF);

  SAB_CHECK(sab_test_com_call(primary, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(back, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(z, SAB_S7_RELEASE, 0) == 1);
  SAB_CHECK(sab_test_com_call(z, SAB_S7_RELEASE, 0) == 0);
}

static void test_blits(void) {
  uint32_t dst = make_surface(SAB_DDSD_CAPS | SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT, 8,
                              8, SAB_DDSCAPS_OFFSCREENPLAIN, 0, SAB_FMT_RGB565,
                              true);
  uint32_t src = make_surface(SAB_DDSD_CAPS | SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT, 4,
                              4, SAB_DDSCAPS_OFFSCREENPLAIN, 0, SAB_FMT_RGB565,
                              true);
  struct sab_surface* ds = sab_surface_from_guest(dst);
  struct sab_surface* ss = sab_surface_from_guest(src);
  SAB_CHECK(ds && ss);

  /* Fill the destination with 0x001F via DDBLT_COLORFILL. */
  uint32_t fx = make_fx(0x001F);
  SAB_CHECK(sab_test_com_call(dst, SAB_S7_BLT, 5, 0, 0, 0, SAB_DDBLT_COLORFILL, fx) ==
            SAB_DD_OK);
  for (uint32_t i = 0; i < 64; ++i) {
    uint16_t p;
    memcpy(&p, ds->pixels + i * 2, 2);
    SAB_CHECK(p == 0x001F);
  }

  /* Source: checkerboard of key color 0xF81F and 0x07E0. */
  for (uint32_t y = 0; y < 4; ++y)
    for (uint32_t x = 0; x < 4; ++x) {
      uint16_t p = ((x + y) & 1) ? 0xF81F : 0x07E0;
      memcpy(ss->pixels + y * ss->pitch + x * 2, &p, 2);
    }
  uint32_t ck = sab_guest_alloc(8, 4);
  sab_wr32(ck, 0xF81F);
  SAB_CHECK(sab_test_com_call(src, SAB_S7_SETCOLORKEY, 2, SAB_DDCKEY_SRCBLT, ck) ==
            SAB_DD_OK);
  uint32_t ck_out = sab_guest_alloc(8, 4);
  SAB_CHECK(sab_test_com_call(src, SAB_S7_GETCOLORKEY, 2, SAB_DDCKEY_SRCBLT, ck_out) ==
            SAB_DD_OK);
  SAB_CHECK(sab_rd32(ck_out) == 0xF81F);

  /* Color-keyed BltFast at (1,1). */
  uint32_t src_rect = make_rect(0, 0, 4, 4);
  SAB_CHECK(sab_test_com_call(dst, SAB_S7_BLTFAST, 5, 1, 1, src, src_rect,
                              SAB_DDBLTFAST_SRCCOLORKEY) == SAB_DD_OK);
  for (uint32_t y = 0; y < 4; ++y)
    for (uint32_t x = 0; x < 4; ++x) {
      uint16_t p;
      memcpy(&p, ds->pixels + (y + 1) * ds->pitch + (x + 1) * 2, 2);
      uint16_t expected = ((x + y) & 1) ? 0x001F : 0x07E0;
      SAB_CHECK(p == expected);
    }

  /* Regular Blt with a source rect and clipping at the left edge. */
  uint32_t dst_rect = make_rect(-2, 0, 2, 4);
  SAB_CHECK(sab_test_com_call(dst, SAB_S7_BLT, 5, dst_rect, src, src_rect,
                              SAB_DDBLT_KEYSRC, 0) == SAB_DD_OK);
  uint16_t p;
  memcpy(&p, ds->pixels + 0, 2);
  SAB_CHECK(p == 0x07E0); /* source x=2 (even) */

  /* Color-fill a sub-rectangle. */
  uint32_t fill_rect = make_rect(4, 4, 8, 8);
  uint32_t fx2 = make_fx(0x1234);
  SAB_CHECK(sab_test_com_call(dst, SAB_S7_BLT, 5, fill_rect, 0, 0,
                              SAB_DDBLT_COLORFILL, fx2) == SAB_DD_OK);
  memcpy(&p, ds->pixels + 7 * ds->pitch + 7 * 2, 2);
  SAB_CHECK(p == 0x1234);

  /* DDBLT_KEYSRCOVERRIDE uses the key from DDBLTFX. */
  struct sab_dd_bltfx* fx3 = (struct sab_dd_bltfx*)SAB_G2H(fx);
  fx3->ddckSrcColorkey.dwColorSpaceLowValue = 0x07E0;
  fx3->ddckSrcColorkey.dwColorSpaceHighValue = 0x07E0;
  uint32_t dst_rect2 = make_rect(4, 0, 8, 4);
  SAB_CHECK(sab_test_com_call(dst, SAB_S7_BLT, 5, dst_rect2, src, src_rect,
                              SAB_DDBLT_KEYSRCOVERRIDE, fx) == SAB_DD_OK);
  memcpy(&p, ds->pixels + 4 * 2, 2);
  SAB_CHECK(p == 0x001F); /* source (0,0) matches the override key -> skipped */
  memcpy(&p, ds->pixels + 5 * 2, 2);
  SAB_CHECK(p == 0xF81F); /* source (1,0) is not keyed -> copied */

  SAB_CHECK(sab_test_com_call(dst, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(src, SAB_S7_RELEASE, 0) == 0);
}

static int g_modes;
static uint32_t g_last_w, g_last_h, g_last_bpp;

static void enum_mode_cb(void) {
  uint32_t desc = ARG(0);
  g_modes += 1;
  g_last_w = sab_rd32(desc + 12);
  g_last_h = sab_rd32(desc + 8);
  g_last_bpp = sab_rd32(desc + 72 + 12);
  (void)ARG(1);
  g_eax = 1;
}

static void test_enum_modes(void) {
  uint32_t cb = sab_register_host_fn("test_enum_mode", enum_mode_cb, 8);
  g_modes = 0;
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_ENUMDISPLAYMODES, 4, 0, 0, 0, cb) ==
            SAB_DD_OK);
  SAB_CHECK(g_modes == 6);
  SAB_CHECK(g_last_w == 1024 && g_last_h == 768 && g_last_bpp == 32);

  uint32_t filter = make_desc(SAB_DDSD_WIDTH, 640, 0,
                              SAB_DDSCAPS_PRIMARYSURFACE, 0, SAB_FMT_UNKNOWN, false);
  g_modes = 0;
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_ENUMDISPLAYMODES, 4, 0, filter, 0,
                              cb) == SAB_DD_OK);
  SAB_CHECK(g_modes == 2);
}

static void fake_d3d_create(void) {
  uint32_t out = ARG(1);
  sab_wr32(out, 0x11223344u);
  g_eax = SAB_DD_OK;
}

static const struct sab_export fake_d3d_export[] = {
    {"SAB_D3D", "CreateDirect3D7", 0, fake_d3d_create, 8},
};

static void test_query_interface(void) {
  uint32_t iid7 = alloc_iid(&SAB_IID_IDirectDraw7);
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t refs = sab_test_com_call(g_ddraw, SAB_DD7_ADDREF, 0);
  SAB_CHECK(refs >= 2);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_QUERYINTERFACE, 2, iid7, out) ==
            SAB_DD_OK);
  SAB_CHECK(sab_rd32(out) == g_ddraw);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_RELEASE, 0) == refs);

  uint32_t iid3d = alloc_iid(&SAB_IID_IDirect3D7);
  sab_wr32(out, 0xDEADBEEF);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_QUERYINTERFACE, 2, iid3d, out) ==
            SAB_E_NOINTERFACE);
  SAB_CHECK(sab_rd32(out) == 0);

  sab_register_exports(fake_d3d_export, 1);
  sab_wr32(out, 0);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_QUERYINTERFACE, 2, iid3d, out) ==
            SAB_DD_OK);
  SAB_CHECK(sab_rd32(out) == 0x11223344u);

  uint32_t offscreen = make_surface(0, 2, 2, SAB_DDSCAPS_OFFSCREENPLAIN, 0,
                                    SAB_FMT_RGB565, true);
  uint32_t texture = make_surface(0, 2, 2, SAB_DDSCAPS_TEXTURE, 0, SAB_FMT_RGB565,
                                  true);
  uint32_t iid1 = alloc_iid(&SAB_IID_IDirectDrawSurface);
  uint32_t iidtex = alloc_iid(&SAB_IID_IDirect3DTexture2);
  uint32_t iidgamma = alloc_iid(&SAB_IID_IDirectDrawGammaControl);

  SAB_CHECK(sab_test_com_call(offscreen, SAB_S7_QUERYINTERFACE, 2, iid1, out) ==
            SAB_DD_OK);
  uint32_t alias = sab_rd32(out);
  SAB_CHECK(alias != 0 && alias != offscreen);
  SAB_CHECK(sab_surface_from_guest(alias) == sab_surface_from_guest(offscreen));

  /* The v1 alias writes a 108-byte DDSURFACEDESC and a 4-byte DDSCAPS, never
   * the 124-byte/16-byte v7 layout. */
  uint32_t v1desc = sab_guest_alloc(108 + 8, 4);
  memset(SAB_G2H(v1desc), 0xAA, 108 + 8);
  sab_wr32(v1desc, 108);
  SAB_CHECK(sab_test_com_call(alias, 22, 1, v1desc) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(v1desc) == 108);
  SAB_CHECK(sab_rd32(v1desc + 12) == 2);
  for (int i = 0; i < 8; ++i) SAB_CHECK(sab_rd8(v1desc + 108 + i) == 0xAA);
  uint32_t v1caps = sab_guest_alloc(4 + 8, 4);
  memset(SAB_G2H(v1caps), 0xAA, 4 + 8);
  SAB_CHECK(sab_test_com_call(alias, 14, 1, v1caps) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(v1caps) & SAB_DDSCAPS_OFFSCREENPLAIN);
  for (int i = 0; i < 8; ++i) SAB_CHECK(sab_rd8(v1caps + 4 + i) == 0xAA);

  SAB_CHECK(sab_test_com_call(offscreen, SAB_S7_QUERYINTERFACE, 2, iidtex, out) ==
            SAB_E_NOINTERFACE);
  SAB_CHECK(sab_test_com_call(texture, SAB_S7_QUERYINTERFACE, 2, iidtex, out) ==
            SAB_DD_OK);
  uint32_t tex_alias = sab_rd32(out);
  SAB_CHECK(sab_surface_from_guest(tex_alias) == sab_surface_from_guest(texture));
  uint32_t handle = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(tex_alias, SAB_T2_GETHANDLE, 2, 0, handle) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(handle) == texture);

  SAB_CHECK(sab_test_com_call(offscreen, SAB_S7_QUERYINTERFACE, 2, iidgamma, out) ==
            SAB_DD_OK);
  uint32_t gamma = sab_rd32(out);
  SAB_CHECK(gamma != 0);
  uint32_t ramp = sab_guest_alloc(sizeof(struct sab_dd_gammaramp), 4);
  SAB_CHECK(sab_test_com_call(gamma, SAB_GAMMA_GETGAMMARAMP, 2, 0, ramp) == SAB_DD_OK);
  SAB_CHECK(sab_rd16(ramp + 2 * 10) == 10 * 257);
  struct sab_dd_gammaramp* r = (struct sab_dd_gammaramp*)SAB_G2H(ramp);
  r->red[10] = 0x1234;
  SAB_CHECK(sab_test_com_call(gamma, SAB_GAMMA_SETGAMMARAMP, 2, 0, ramp) == SAB_DD_OK);
  SAB_CHECK(sab_test_com_call(gamma, SAB_GAMMA_GETGAMMARAMP, 2, 0, ramp) == SAB_DD_OK);
  SAB_CHECK(sab_rd16(ramp + 2 * 10) == 0x1234);

  SAB_CHECK(sab_test_com_call(alias, SAB_S7_RELEASE, 0) == 1);
  SAB_CHECK(sab_test_com_call(tex_alias, SAB_S7_RELEASE, 0) == 1);
  SAB_CHECK(sab_test_com_call(offscreen, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(texture, SAB_S7_RELEASE, 0) == 0);
}

static void test_palette_and_dc(void) {
  uint32_t entries = sab_guest_alloc(256 * 4, 4);
  for (uint32_t i = 0; i < 256; ++i) {
    struct sab_dd_paletteentry* e =
        (struct sab_dd_paletteentry*)SAB_G2H(entries + i * 4);
    e->peRed = (uint8_t)i;
    e->peGreen = (uint8_t)(255 - i);
    e->peBlue = (uint8_t)(i ^ 0x55);
    e->peFlags = 0;
  }
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_CREATEPALETTE, 4,
                              SAB_DDPCAPS_8BIT | SAB_DDPCAPS_INITIALIZE, entries, out,
                              0) == SAB_DD_OK);
  uint32_t pal = sab_rd32(out);
  SAB_CHECK(pal != 0);

  uint32_t got = sab_guest_alloc(3 * 4, 4);
  SAB_CHECK(sab_test_com_call(pal, SAB_PAL_GETENTRIES, 4, 0, 5, 3, got) == SAB_DD_OK);
  struct sab_dd_paletteentry e5, e0;
  memcpy(&e5, SAB_G2H(got), 4);
  memcpy(&e0, SAB_G2H(entries + 5 * 4), 4);
  SAB_CHECK(memcmp(&e5, &e0, 4) == 0);

  uint32_t caps = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(pal, SAB_PAL_GETCAPS, 1, caps) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(caps) & SAB_DDPCAPS_8BIT);

  uint32_t surface8 = make_surface(SAB_DDSD_CAPS | SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT, 4,
                                   1, SAB_DDSCAPS_OFFSCREENPLAIN, 0, SAB_FMT_PAL8,
                                   true);
  SAB_CHECK(sab_test_com_call(surface8, SAB_S7_SETPALETTE, 1, pal) == SAB_DD_OK);
  uint32_t pal_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(surface8, SAB_S7_GETPALETTE, 1, pal_out) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(pal_out) == pal);

  uint32_t dc_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(surface8, SAB_S7_GETDC, 1, dc_out) == SAB_DD_OK);
  uint32_t dc = sab_rd32(dc_out);
  SAB_CHECK(dc != 0);
  SAB_CHECK(sab_surface_from_dc(dc) == sab_surface_from_guest(surface8));
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_GETSURFACEFROMDC, 2, dc, out) ==
            SAB_DD_OK);
  SAB_CHECK(sab_rd32(out) == surface8);
  SAB_CHECK(sab_test_com_call(surface8, SAB_S7_RELEASEDC, 1, dc) == SAB_DD_OK);

  SAB_CHECK(sab_test_com_call(surface8, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(pal, SAB_PAL_RELEASE, 0) == 0);
}

static void test_clipper_and_caps(void) {
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_CREATECLIPPER, 3, 0, out, 0) ==
            SAB_DD_OK);
  uint32_t clipper = sab_rd32(out);
  SAB_CHECK(clipper != 0);
  SAB_CHECK(sab_test_com_call(clipper, SAB_CLIP_SETHWND, 2, 0, 0x1234) == SAB_DD_OK);
  uint32_t hwnd_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(clipper, SAB_CLIP_GETHWND, 1, hwnd_out) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(hwnd_out) == 0x1234);

  uint32_t caps = sab_guest_alloc(sizeof(struct sab_dd_caps), 4);
  sab_wr32(caps, sizeof(struct sab_dd_caps));
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_GETCAPS, 2, caps, 0) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(caps + 4) & SAB_DDCAPS_3D);
  SAB_CHECK(sab_rd32(caps + 60) >= 64u * 1024u * 1024u);

  uint32_t mode = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  sab_wr32(mode, sizeof(struct sab_dd_surfacedesc2));
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_GETDISPLAYMODE, 1, mode) == SAB_DD_OK);
  SAB_CHECK(sab_rd32(mode + 12) == 640 && sab_rd32(mode + 8) == 480);

  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_SETCOOPERATIVELEVEL, 2, 0x10001,
                              0x13) == SAB_DD_OK);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_SETDISPLAYMODE, 5, 640, 480, 16, 0,
                              0) == SAB_DD_OK);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_TESTCOOPERATIVELEVEL, 0) == SAB_DD_OK);
  SAB_CHECK(sab_test_com_call(clipper, SAB_CLIP_RELEASE, 0) == 0);
}

int main(void) {
  sab_test_init();
  sab_register_ddraw();
  uint32_t create_ex = sab_lookup_export("DDRAW.DLL", "DirectDrawCreateEx", 0);
  SAB_CHECK(create_ex != 0);
  uint32_t iid7 = alloc_iid(&SAB_IID_IDirectDraw7);
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t hr = sab_test_call(create_ex, 4, 0, out, iid7, 0);
  SAB_CHECK(hr == SAB_DD_OK);
  g_ddraw = sab_rd32(out);
  SAB_CHECK(g_ddraw != 0);

  test_vtables();
  test_primary_chain();
  test_blits();
  test_enum_modes();
  test_query_interface();
  test_palette_and_dc();
  test_clipper_and_caps();

  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_RELEASE, 0) == 1);
  SAB_CHECK(sab_test_com_call(g_ddraw, SAB_DD7_RELEASE, 0) == 0);
  sab_ddraw_delete_all_surfaces();
  printf("test_surface: all checks passed\n");
  return 0;
}
