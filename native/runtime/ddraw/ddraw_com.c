/* Guest-layout assertions, IID constants, COM vtables and the gamma-control
 * interface shared by the DirectDraw and surface objects. */
#include "ddraw_internal.h"

#include <string.h>

/* The binding contract is 32-bit guest layout. */
_Static_assert(sizeof(struct sab_dd_pixelformat) == 32, "DDPIXELFORMAT is 32 bytes");
_Static_assert(sizeof(struct sab_dd_colorkey) == 8, "DDCOLORKEY is 8 bytes");
_Static_assert(sizeof(struct sab_dd_caps2) == 16, "DDSCAPS2 is 16 bytes");
_Static_assert(sizeof(struct sab_dd_surfacedesc2) == 124, "DDSURFACEDESC2 is 124 bytes");
_Static_assert(sizeof(struct sab_dd_surfacedesc1) == 108, "DDSURFACEDESC is 108 bytes");
_Static_assert(sizeof(struct sab_dd_rect) == 16, "RECT is 16 bytes");
_Static_assert(sizeof(struct sab_dd_bltfx) == 100, "DDBLTFX is 100 bytes");
_Static_assert(sizeof(struct sab_dd_caps) == 380, "DDCAPS_DX7 is 380 bytes");
_Static_assert(sizeof(struct sab_dd_deviceidentifier2) == 1068,
               "DDDEVICEIDENTIFIER2 is 1068 bytes");
_Static_assert(sizeof(struct sab_dd_gammaramp) == 1536, "DDGAMMARAMP is 1536 bytes");
_Static_assert(sizeof(struct sab_dd_paletteentry) == 4, "PALETTEENTRY is 4 bytes");

_Static_assert(SAB_DD7_METHOD_COUNT == 30, "IDirectDraw7 has 30 methods");
_Static_assert(SAB_S7_METHOD_COUNT == 49, "IDirectDrawSurface7 has 49 methods");
_Static_assert(SAB_T2_METHOD_COUNT == 6, "IDirect3DTexture2 has 6 methods");
_Static_assert(SAB_PAL_METHOD_COUNT == 7, "IDirectDrawPalette has 7 methods");
_Static_assert(SAB_CLIP_METHOD_COUNT == 9, "IDirectDrawClipper has 9 methods");
_Static_assert(SAB_GAMMA_METHOD_COUNT == 5, "IDirectDrawGammaControl has 5 methods");

const struct sab_dd_iid SAB_IID_IUnknown = {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                             0x00, 0x00, 0xC0, 0x00, 0x00, 0x00,
                                             0x00, 0x00, 0x00, 0x46}};
const struct sab_dd_iid SAB_IID_IDirectDraw7 = {{0xC0, 0x5E, 0xE6, 0x15, 0x9C, 0x3B,
                                                 0xD2, 0x11, 0xB9, 0x2F, 0x00, 0x60,
                                                 0x97, 0x97, 0xEA, 0x5B}};
const struct sab_dd_iid SAB_IID_IDirectDrawSurface7 = {{0x80, 0x5A, 0x67, 0x06, 0x9B,
                                                        0x3B, 0xD2, 0x11, 0xB9, 0x2F,
                                                        0x00, 0x60, 0x97, 0x97, 0xEA,
                                                        0x5B}};
const struct sab_dd_iid SAB_IID_IDirectDrawSurface = {{0x81, 0xDB, 0x14, 0x6C, 0x33,
                                                       0xA7, 0xCE, 0x11, 0xA5, 0x21,
                                                       0x00, 0x20, 0xAF, 0x0B, 0xE5,
                                                       0x60}};
const struct sab_dd_iid SAB_IID_IDirectDrawPalette = {{0x84, 0xDB, 0x14, 0x6C, 0x33,
                                                       0xA7, 0xCE, 0x11, 0xA5, 0x21,
                                                       0x00, 0x20, 0xAF, 0x0B, 0xE5,
                                                       0x60}};
const struct sab_dd_iid SAB_IID_IDirectDrawClipper = {{0x85, 0xDB, 0x14, 0x6C, 0x33,
                                                       0xA7, 0xCE, 0x11, 0xA5, 0x21,
                                                       0x00, 0x20, 0xAF, 0x0B, 0xE5,
                                                       0x60}};
const struct sab_dd_iid SAB_IID_IDirectDrawGammaControl = {
    {0x3E, 0x1C, 0xC1, 0x69, 0x6B, 0xB4, 0xD1, 0x11, 0xAD, 0x7A,
     0x00, 0xC0, 0x4F, 0xC2, 0x9B, 0x4E}};
const struct sab_dd_iid SAB_IID_IDirect3D7 = {{0x77, 0x9E, 0x04, 0xF5, 0x61, 0x48,
                                               0xD2, 0x11, 0xA4, 0x07, 0x00, 0xA0,
                                               0xC9, 0x06, 0x29, 0xA8}};
const struct sab_dd_iid SAB_IID_IDirect3DTexture2 = {{0x02, 0x15, 0x28, 0x93, 0xF8,
                                                      0x8C, 0xD0, 0x11, 0x89, 0xAB,
                                                      0x00, 0xA0, 0xC9, 0x05, 0x41,
                                                      0x29}};

bool sab_dd_iid_equal(uint32_t riid_va, const struct sab_dd_iid* iid) {
  if (riid_va == 0 || iid == NULL) return false;
  return memcmp(SAB_G2H(riid_va), iid->b, 16) == 0;
}

uint32_t sab_ddraw_vtable(const struct sab_com_method* methods, size_t count,
                          uint32_t* cache) {
  if (*cache != 0) return *cache;
  uint32_t vt = sab_guest_alloc((uint32_t)(4 * count), 4);
  if (vt == 0) return 0;
  for (size_t i = 0; i < count; ++i) {
    uint32_t fn = sab_register_host_fn(methods[i].name, methods[i].fn,
                                       methods[i].arg_bytes);
    sab_wr32(vt + 4 * (uint32_t)i, fn);
  }
  *cache = vt;
  return vt;
}

uint32_t sab_ddraw_object_new(uint32_t vtable, uint32_t extra_bytes) {
  if (vtable == 0) return 0;
  uint32_t obj = sab_guest_alloc(4 + extra_bytes, 8);
  if (obj == 0) return 0;
  sab_wr32(obj, vtable);
  return obj;
}

/* ── IDirectDrawGammaControl ──────────────────────────────────────────── */
static void gamma_QueryInterface(void) {
  uint32_t riid = ARG(1), out = ARG(2);
  if (out == 0 || riid == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (sab_dd_iid_equal(riid, &SAB_IID_IUnknown) ||
      sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawGammaControl)) {
    uint32_t refs = sab_rd32(ARG(0) + 4);
    sab_wr32(ARG(0) + 4, refs + 1);
    sab_wr32(out, ARG(0));
    g_eax = SAB_DD_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = SAB_E_NOINTERFACE;
}

static void gamma_AddRef(void) {
  uint32_t* refs = (uint32_t*)SAB_G2H(ARG(0) + 4);
  *refs += 1;
  g_eax = *refs;
}

static void gamma_Release(void) {
  uint32_t* refs = (uint32_t*)SAB_G2H(ARG(0) + 4);
  if (*refs > 0) *refs -= 1;
  g_eax = *refs;
}

static void gamma_GetGammaRamp(void) {
  uint32_t out = ARG(2);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(out), SAB_G2H(ARG(0) + 8), sizeof(struct sab_dd_gammaramp));
  g_eax = SAB_DD_OK;
}

static void gamma_SetGammaRamp(void) {
  uint32_t in = ARG(2);
  if (in == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(ARG(0) + 8), SAB_G2H(in), sizeof(struct sab_dd_gammaramp));
  g_eax = SAB_DD_OK;
}

static const struct sab_com_method gamma_methods[SAB_GAMMA_METHOD_COUNT] = {
    [SAB_GAMMA_QUERYINTERFACE] = {"IDirectDrawGammaControl::QueryInterface",
                                  gamma_QueryInterface, 3 * 4},
    [SAB_GAMMA_ADDREF] = {"IDirectDrawGammaControl::AddRef", gamma_AddRef, 4},
    [SAB_GAMMA_RELEASE] = {"IDirectDrawGammaControl::Release", gamma_Release, 4},
    [SAB_GAMMA_GETGAMMARAMP] = {"IDirectDrawGammaControl::GetGammaRamp",
                                gamma_GetGammaRamp, 3 * 4},
    [SAB_GAMMA_SETGAMMARAMP] = {"IDirectDrawGammaControl::SetGammaRamp",
                                gamma_SetGammaRamp, 3 * 4},
};

uint32_t sab_ddraw_gamma_new(void) {
  static uint32_t cache;
  uint32_t vt = sab_ddraw_vtable(gamma_methods, SAB_GAMMA_METHOD_COUNT, &cache);
  uint32_t obj = sab_ddraw_object_new(vt, 4 + sizeof(struct sab_dd_gammaramp));
  if (obj == 0) return 0;
  sab_wr32(obj + 4, 1);
  struct sab_dd_gammaramp* ramp = (struct sab_dd_gammaramp*)SAB_G2H(obj + 8);
  for (uint32_t i = 0; i < 256; ++i) {
    ramp->red[i] = (uint16_t)(i * 257u);
    ramp->green[i] = (uint16_t)(i * 257u);
    ramp->blue[i] = (uint16_t)(i * 257u);
  }
  return obj;
}
