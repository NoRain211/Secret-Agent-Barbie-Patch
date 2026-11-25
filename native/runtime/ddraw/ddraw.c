/* DirectDraw 7: DDRAW.DLL exports, IDirectDraw7 and presentation policy.
 *
 * The display mode is logical only. SetDisplayMode records the game's
 * 640x480x16 mode; the real window keeps its size and ddraw letterboxes the
 * primary surface into it. */
#include "ddraw_internal.h"

#include <stdlib.h>
#include <string.h>

static uint32_t g_mode_w = 640, g_mode_h = 480, g_mode_bpp = 16;
static uint32_t g_coop_hwnd, g_coop_flags;

struct ddraw_instance {
  uint32_t obj;
  int refs;
  uint32_t hwnd;
  uint32_t coop_flags;
  bool initialized;
  struct ddraw_instance* next;
};

static struct ddraw_instance* g_instances;

static struct ddraw_instance* instance_from_this(uint32_t va) {
  for (struct ddraw_instance* i = g_instances; i != NULL; i = i->next)
    if (i->obj == va) return i;
  return NULL;
}

uint32_t sab_ddraw_display_width(void) { return g_mode_w; }
uint32_t sab_ddraw_display_height(void) { return g_mode_h; }
uint32_t sab_ddraw_display_bpp(void) { return g_mode_bpp; }

void sab_gfx_display_mode(uint32_t* width, uint32_t* height, uint32_t* bpp) {
  if (width) *width = g_mode_w;
  if (height) *height = g_mode_h;
  if (bpp) *bpp = g_mode_bpp;
}

/* ── Mode descriptions ────────────────────────────────────────────────── */
static enum sab_pixel_format format_for_bpp(uint32_t bpp) {
  if (bpp == 8) return SAB_FMT_PAL8;
  if (bpp == 32 || bpp == 24) return SAB_FMT_XRGB8888;
  return SAB_FMT_RGB565;
}

static void mode_desc(uint32_t width, uint32_t height, uint32_t bpp,
                      struct sab_dd_surfacedesc2* d) {
  memset(d, 0, sizeof(*d));
  d->dwSize = sizeof(*d);
  d->dwFlags = SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT | SAB_DDSD_PIXELFORMAT |
               SAB_DDSD_REFRESHRATE;
  d->dwWidth = width;
  d->dwHeight = height;
  d->dwRefreshRate = 60;
  enum sab_pixel_format f = format_for_bpp(bpp);
  sab_dd_format_to_ddpf(f, 0, &d->ddpfPixelFormat);
  d->ddsCaps.dwCaps = SAB_DDSCAPS_PRIMARYSURFACE;
}

/* ── DDCAPS ───────────────────────────────────────────────────────────── */
static void fill_caps(struct sab_dd_caps* c) {
  memset(c, 0, sizeof(*c));
  c->dwSize = sizeof(*c);
  c->dwCaps = SAB_DDCAPS_3D | SAB_DDCAPS_BLT | SAB_DDCAPS_BLTCOLORFILL |
              SAB_DDCAPS_BLTSTRETCH | SAB_DDCAPS_COLORKEY |
              SAB_DDCAPS_COLORKEYHWASSIST | SAB_DDCAPS_GDI | SAB_DDCAPS_PALETTE |
              SAB_DDCAPS_READSCANLINE | SAB_DDCAPS_ZBLTS | SAB_DDCAPS_CANBLTSYSMEM;
  c->dwCaps2 = SAB_DDCAPS2_CANRENDERWINDOWED | SAB_DDCAPS2_NOPAGELOCKREQUIRED |
               SAB_DDCAPS2_WIDESURFACES;
  c->dwPalCaps = SAB_DDPCAPS_8BIT | SAB_DDPCAPS_ALLOW256;
  c->dwZBufferBitDepths = SAB_DDBD_16 | SAB_DDBD_24 | SAB_DDBD_32;
  c->dwVidMemTotal = 128u * 1024u * 1024u;
  c->dwVidMemFree = 112u * 1024u * 1024u;
  c->dwAlignStrideAlign = 4;
  for (int i = 0; i < 8; ++i) c->dwRops[i] = 0xFFFFFFFFu;
  c->ddsOldCaps = SAB_DDSCAPS_PRIMARYSURFACE | SAB_DDSCAPS_OFFSCREENPLAIN |
                  SAB_DDSCAPS_TEXTURE | SAB_DDSCAPS_ZBUFFER |
                  SAB_DDSCAPS_BACKBUFFER | SAB_DDSCAPS_FLIP | SAB_DDSCAPS_COMPLEX;
  c->ddsCaps.dwCaps = c->ddsOldCaps | SAB_DDSCAPS_VIDEOMEMORY |
                      SAB_DDSCAPS_3DDEVICE | SAB_DDSCAPS_ALPHA |
                      SAB_DDSCAPS_MIPMAP | SAB_DDSCAPS_PALETTE |
                      SAB_DDSCAPS_SYSTEMMEMORY | SAB_DDSCAPS_LOCALVIDMEM;
}

static void write_caps(uint32_t va) {
  if (va == 0) return;
  struct sab_dd_caps caps;
  fill_caps(&caps);
  uint32_t size = sab_rd32(va);
  if (size == 0 || size > sizeof(caps)) size = sizeof(caps);
  memcpy(SAB_G2H(va), &caps, size);
}

/* ── IDirectDraw7 methods ─────────────────────────────────────────────── */
static void dd_QueryInterface(void) {
  struct ddraw_instance* dd = instance_from_this(ARG(0));
  uint32_t riid = ARG(1), out = ARG(2);
  if (dd == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (riid == 0 || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (sab_dd_iid_equal(riid, &SAB_IID_IUnknown) ||
      sab_dd_iid_equal(riid, &SAB_IID_IDirectDraw7)) {
    dd->refs += 1;
    sab_wr32(out, dd->obj);
    g_eax = SAB_DD_OK;
    return;
  }
  if (sab_dd_iid_equal(riid, &SAB_IID_IDirect3D7)) {
    uint32_t create = sab_lookup_export("SAB_D3D", "CreateDirect3D7", 0);
    if (create == 0) {
      sab_wr32(out, 0);
      g_eax = SAB_E_NOINTERFACE;
      return;
    }
    sab_wr32(out, 0);
    uint32_t args[2] = {dd->obj, out};
    g_eax = sab_call_guest(create, 2, args);
    return;
  }
  if (sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawGammaControl)) {
    uint32_t gamma = sab_ddraw_gamma_new();
    if (gamma == 0) {
      sab_wr32(out, 0);
      g_eax = SAB_DDERR_OUTOFMEMORY;
      return;
    }
    ++*(uint32_t*)SAB_G2H(gamma + 4);
    sab_wr32(out, gamma);
    g_eax = SAB_DD_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = SAB_E_NOINTERFACE;
}

static void dd_AddRef(void) {
  struct ddraw_instance* dd = instance_from_this(ARG(0));
  g_eax = dd ? (uint32_t)++dd->refs : 0;
}

static void dd_Release(void) {
  uint32_t va = ARG(0);
  struct ddraw_instance** pp = &g_instances;
  while (*pp != NULL) {
    struct ddraw_instance* dd = *pp;
    if (dd->obj == va) {
      dd->refs -= 1;
      if (dd->refs > 0) {
        g_eax = (uint32_t)dd->refs;
        return;
      }
      *pp = dd->next;
      free(dd);
      g_eax = 0;
      return;
    }
    pp = &dd->next;
  }
  g_eax = 0;
}

static void dd_Compact(void) { g_eax = SAB_DD_OK; }

static void dd_CreateClipper(void) {
  uint32_t flags = ARG(1), out = ARG(2), outer = ARG(3);
  if (out == 0 || outer != 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t clipper = 0;
  uint32_t hr = sab_ddraw_create_clipper(flags, &clipper);
  if (hr == SAB_DD_OK) sab_wr32(out, clipper);
  g_eax = hr;
}

static void dd_CreatePalette(void) {
  uint32_t flags = ARG(1), entries = ARG(2), out = ARG(3), outer = ARG(4);
  if (out == 0 || outer != 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t palette = 0;
  uint32_t hr = sab_ddraw_create_palette(flags, entries, &palette);
  if (hr == SAB_DD_OK) sab_wr32(out, palette);
  g_eax = hr;
}

static void dd_CreateSurface(void) {
  uint32_t desc = ARG(1), out = ARG(2), outer = ARG(3);
  if (out == 0 || outer != 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t surface = 0;
  uint32_t hr = sab_ddraw_create_surface(desc, &surface);
  if (hr == SAB_DD_OK) sab_wr32(out, surface);
  g_eax = hr;
}

static void dd_DuplicateSurface(void) {
  uint32_t src = ARG(1), out = ARG(2);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t surface = 0;
  uint32_t hr = sab_ddraw_duplicate_surface(src, &surface);
  if (hr == SAB_DD_OK) sab_wr32(out, surface);
  g_eax = hr;
}

struct mode_entry {
  uint32_t width, height, bpp;
};

static const struct mode_entry k_modes[] = {
    {640, 480, 16},  {640, 480, 32},  {800, 600, 16},
    {800, 600, 32},  {1024, 768, 16}, {1024, 768, 32},
};

static void dd_EnumDisplayModes(void) {
  uint32_t flags = ARG(1), filter_va = ARG(2), ctx = ARG(3), cb = ARG(4);
  (void)flags;
  if (cb == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t want_w = 0, want_h = 0, want_bpp = 0;
  if (filter_va != 0) {
    struct sab_dd_surfacedesc2 f;
    uint32_t size = sab_rd32(filter_va);
    if (size >= sizeof(struct sab_dd_surfacedesc2)) {
      memcpy(&f, SAB_G2H(filter_va), sizeof(f));
      if (f.dwFlags & SAB_DDSD_WIDTH) want_w = f.dwWidth;
      if (f.dwFlags & SAB_DDSD_HEIGHT) want_h = f.dwHeight;
      if (f.dwFlags & SAB_DDSD_PIXELFORMAT)
        want_bpp = f.ddpfPixelFormat.dwRGBBitCount;
    }
  }
  uint32_t desc_va = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  if (desc_va == 0) {
    g_eax = SAB_DDERR_OUTOFMEMORY;
    return;
  }
  uint32_t result = SAB_DD_OK;
  for (size_t i = 0; i < sizeof(k_modes) / sizeof(k_modes[0]); ++i) {
    if (want_w && k_modes[i].width != want_w) continue;
    if (want_h && k_modes[i].height != want_h) continue;
    if (want_bpp && k_modes[i].bpp != want_bpp) continue;
    struct sab_dd_surfacedesc2 d;
    mode_desc(k_modes[i].width, k_modes[i].height, k_modes[i].bpp, &d);
    memcpy(SAB_G2H(desc_va), &d, sizeof(d));
    uint32_t args[2] = {desc_va, ctx};
    if (sab_call_guest(cb, 2, args) == 0) break;
  }
  sab_guest_free(desc_va);
  g_eax = result;
}

static void dd_EnumSurfaces(void) {
  g_eax = sab_ddraw_enum_surfaces(ARG(1), ARG(2), ARG(3), ARG(4));
}

static void dd_FlipToGDISurface(void) { g_eax = SAB_DD_OK; }

static void dd_GetCaps(void) {
  write_caps(ARG(1));
  write_caps(ARG(2));
  g_eax = SAB_DD_OK;
}

static void dd_GetDisplayMode(void) {
  uint32_t out = ARG(1);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  struct sab_dd_surfacedesc2 d;
  mode_desc(g_mode_w, g_mode_h, g_mode_bpp, &d);
  uint32_t size = sab_rd32(out);
  if (size == 0 || size > sizeof(d)) size = sizeof(d);
  memcpy(SAB_G2H(out), &d, size);
  g_eax = SAB_DD_OK;
}

static void dd_GetFourCCCodes(void) {
  uint32_t count = ARG(1), codes = ARG(2);
  if (count == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  sab_wr32(count, 0);
  (void)codes;
  g_eax = SAB_DD_OK;
}

static void dd_GetGDISurface(void) {
  uint32_t out = ARG(1);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t primary = sab_ddraw_primary_va();
  if (primary == 0) {
    sab_wr32(out, 0);
    g_eax = SAB_DDERR_NOTFOUND;
    return;
  }
  sab_wr32(out, primary);
  g_eax = SAB_DD_OK;
}

static void dd_GetMonitorFrequency(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 60);
  g_eax = SAB_DD_OK;
}

static void dd_GetScanLine(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  g_eax = SAB_DD_OK;
}

static void dd_GetVerticalBlankStatus(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  g_eax = SAB_DD_OK;
}

static void dd_Initialize(void) {
  struct ddraw_instance* dd = instance_from_this(ARG(0));
  if (dd == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (dd->initialized) {
    g_eax = SAB_DDERR(5);
    return;
  }
  dd->initialized = true;
  g_eax = SAB_DD_OK;
}

static void dd_RestoreDisplayMode(void) {
  g_mode_w = 640;
  g_mode_h = 480;
  g_mode_bpp = 16;
  g_eax = SAB_DD_OK;
}

static void dd_SetCooperativeLevel(void) {
  struct ddraw_instance* dd = instance_from_this(ARG(0));
  if (dd == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  dd->hwnd = ARG(1);
  dd->coop_flags = ARG(2);
  g_coop_hwnd = ARG(1);
  g_coop_flags = ARG(2);
  sab_log("ddraw: SetCooperativeLevel hwnd=0x%08x flags=0x%x", ARG(1), ARG(2));
  g_eax = SAB_DD_OK;
}

static void dd_SetDisplayMode(void) {
  uint32_t width = ARG(1), height = ARG(2), bpp = ARG(3);
  if (width == 0 || height == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (bpp == 0) bpp = 16;
  if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
    g_eax = SAB_DDERR_UNSUPPORTEDMODE;
    return;
  }
  g_mode_w = width;
  g_mode_h = height;
  g_mode_bpp = bpp;
  sab_log("ddraw: SetDisplayMode %ux%ux%u (logical, window is scaled)", width, height,
          bpp);
  g_eax = SAB_DD_OK;
}

static void dd_WaitForVerticalBlank(void) { g_eax = SAB_DD_OK; }

static void dd_GetAvailableVidMem(void) {
  uint32_t caps = ARG(1), total = ARG(2), free_mem = ARG(3);
  uint32_t wanted = 0;
  if (caps != 0) wanted = sab_rd32(caps);
  uint32_t total_bytes = 128u * 1024u * 1024u;
  uint32_t free_bytes = 112u * 1024u * 1024u;
  if (wanted & SAB_DDSCAPS_ZBUFFER) {
    total_bytes = 32u * 1024u * 1024u;
    free_bytes = 28u * 1024u * 1024u;
  } else if (wanted & SAB_DDSCAPS_TEXTURE) {
    total_bytes = 96u * 1024u * 1024u;
    free_bytes = 80u * 1024u * 1024u;
  }
  if (total) sab_wr32(total, total_bytes);
  if (free_mem) sab_wr32(free_mem, free_bytes);
  g_eax = SAB_DD_OK;
}

static void dd_GetSurfaceFromDC(void) {
  uint32_t out = ARG(2);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  g_eax = sab_ddraw_surface_from_dc(ARG(1), out);
}

static void dd_RestoreAllSurfaces(void) { g_eax = SAB_DD_OK; }

static void dd_TestCooperativeLevel(void) { g_eax = SAB_DD_OK; }

static void dd_GetDeviceIdentifier(void) {
  uint32_t out = ARG(1);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  struct sab_dd_deviceidentifier2 id;
  memset(&id, 0, sizeof(id));
  strncpy(id.szDriver, "sab-ddraw", sizeof(id.szDriver) - 1);
  strncpy(id.szDescription, "Secret Agent Barbie native DirectDraw (OpenGL 3.3)",
          sizeof(id.szDescription) - 1);
  id.liDriverVersion = 0x0001000000000000ull;
  id.dwWHQLLevel = 0;
  uint32_t size = sab_rd32(out);
  if (size == 0 || size > sizeof(id)) size = sizeof(id);
  memcpy(SAB_G2H(out), &id, size);
  g_eax = SAB_DD_OK;
}

static void dd_StartModeTest(void) { g_eax = SAB_DD_OK; }

static void dd_EvaluateMode(void) {
  uint32_t timeout = ARG(2);
  if (timeout) sab_wr32(timeout, 0);
  g_eax = SAB_DD_OK;
}

static const struct sab_com_method ddraw7_methods[SAB_DD7_METHOD_COUNT] = {
    [SAB_DD7_QUERYINTERFACE] = {"IDirectDraw7::QueryInterface", dd_QueryInterface,
                                3 * 4},
    [SAB_DD7_ADDREF] = {"IDirectDraw7::AddRef", dd_AddRef, 4},
    [SAB_DD7_RELEASE] = {"IDirectDraw7::Release", dd_Release, 4},
    [SAB_DD7_COMPACT] = {"IDirectDraw7::Compact", dd_Compact, 4},
    [SAB_DD7_CREATECLIPPER] = {"IDirectDraw7::CreateClipper", dd_CreateClipper, 4 * 4},
    [SAB_DD7_CREATEPALETTE] = {"IDirectDraw7::CreatePalette", dd_CreatePalette,
                               5 * 4},
    [SAB_DD7_CREATESURFACE] = {"IDirectDraw7::CreateSurface", dd_CreateSurface, 4 * 4},
    [SAB_DD7_DUPLICATESURFACE] = {"IDirectDraw7::DuplicateSurface",
                                  dd_DuplicateSurface, 3 * 4},
    [SAB_DD7_ENUMDISPLAYMODES] = {"IDirectDraw7::EnumDisplayModes",
                                  dd_EnumDisplayModes, 5 * 4},
    [SAB_DD7_ENUMSURFACES] = {"IDirectDraw7::EnumSurfaces", dd_EnumSurfaces, 5 * 4},
    [SAB_DD7_FLIPTOGDISURFACE] = {"IDirectDraw7::FlipToGDISurface",
                                  dd_FlipToGDISurface, 4},
    [SAB_DD7_GETCAPS] = {"IDirectDraw7::GetCaps", dd_GetCaps, 3 * 4},
    [SAB_DD7_GETDISPLAYMODE] = {"IDirectDraw7::GetDisplayMode", dd_GetDisplayMode,
                                2 * 4},
    [SAB_DD7_GETFOURCCCODES] = {"IDirectDraw7::GetFourCCCodes", dd_GetFourCCCodes,
                                3 * 4},
    [SAB_DD7_GETGDISURFACE] = {"IDirectDraw7::GetGDISurface", dd_GetGDISurface, 2 * 4},
    [SAB_DD7_GETMONITORFREQUENCY] = {"IDirectDraw7::GetMonitorFrequency",
                                     dd_GetMonitorFrequency, 2 * 4},
    [SAB_DD7_GETSCANLINE] = {"IDirectDraw7::GetScanLine", dd_GetScanLine, 2 * 4},
    [SAB_DD7_GETVERTICALBLANKSTATUS] = {"IDirectDraw7::GetVerticalBlankStatus",
                                        dd_GetVerticalBlankStatus, 2 * 4},
    [SAB_DD7_INITIALIZE] = {"IDirectDraw7::Initialize", dd_Initialize, 2 * 4},
    [SAB_DD7_RESTOREDISPLAYMODE] = {"IDirectDraw7::RestoreDisplayMode",
                                    dd_RestoreDisplayMode, 4},
    [SAB_DD7_SETCOOPERATIVELEVEL] = {"IDirectDraw7::SetCooperativeLevel",
                                     dd_SetCooperativeLevel, 3 * 4},
    [SAB_DD7_SETDISPLAYMODE] = {"IDirectDraw7::SetDisplayMode", dd_SetDisplayMode,
                                6 * 4},
    [SAB_DD7_WAITFORVERTICALBLANK] = {"IDirectDraw7::WaitForVerticalBlank",
                                      dd_WaitForVerticalBlank, 3 * 4},
    [SAB_DD7_GETAVAILABLEVIDMEM] = {"IDirectDraw7::GetAvailableVidMem",
                                    dd_GetAvailableVidMem, 4 * 4},
    [SAB_DD7_GETSURFACEFROMDC] = {"IDirectDraw7::GetSurfaceFromDC",
                                  dd_GetSurfaceFromDC, 3 * 4},
    [SAB_DD7_RESTOREALLSURFACES] = {"IDirectDraw7::RestoreAllSurfaces",
                                    dd_RestoreAllSurfaces, 4},
    [SAB_DD7_TESTCOOPERATIVELEVEL] = {"IDirectDraw7::TestCooperativeLevel",
                                      dd_TestCooperativeLevel, 4},
    [SAB_DD7_GETDEVICEIDENTIFIER] = {"IDirectDraw7::GetDeviceIdentifier",
                                     dd_GetDeviceIdentifier, 3 * 4},
    [SAB_DD7_STARTMODETEST] = {"IDirectDraw7::StartModeTest", dd_StartModeTest, 4 * 4},
    [SAB_DD7_EVALUATEMODE] = {"IDirectDraw7::EvaluateMode", dd_EvaluateMode, 3 * 4},
};

/* ── DDRAW.DLL exports ────────────────────────────────────────────────── */
static uint32_t create_ddraw(uint32_t* out_va) {
  static uint32_t cache;
  uint32_t vt = sab_ddraw_vtable(ddraw7_methods, SAB_DD7_METHOD_COUNT, &cache);
  uint32_t obj = sab_ddraw_object_new(vt, 0);
  if (obj == 0) return SAB_DDERR_OUTOFMEMORY;
  struct ddraw_instance* dd = (struct ddraw_instance*)calloc(1, sizeof(*dd));
  if (dd == NULL) return SAB_DDERR_OUTOFMEMORY;
  dd->obj = obj;
  dd->refs = 1;
  dd->initialized = true;
  dd->next = g_instances;
  g_instances = dd;
  *out_va = obj;
  return SAB_DD_OK;
}

static void export_DirectDrawCreateEx(void) {
  uint32_t guid = ARG(0), out = ARG(1), riid = ARG(2), outer = ARG(3);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  /* The primary device: NULL, DDCREATE_HARDWAREONLY (1),
   * DDCREATE_EMULATIONONLY (2), or a pointer to GUID_NULL - the game stores
   * the NULL GUID it got from enumeration as a zeroed struct and passes that. */
  if (guid > 2) {
    static const uint8_t zero[16];
    if (memcmp(SAB_G2H(guid), zero, sizeof(zero)) != 0) {
      g_eax = SAB_DDERR_INVALIDDIRECTDRAWGUID;
      return;
    }
  }
  if (riid == 0 || !sab_dd_iid_equal(riid, &SAB_IID_IDirectDraw7)) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (outer != 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  sab_log("ddraw: DirectDrawCreateEx");
  uint32_t obj = 0;
  uint32_t hr = create_ddraw(&obj);
  if (hr != SAB_DD_OK) {
    g_eax = hr;
    return;
  }
  sab_wr32(out, obj);
  g_eax = SAB_DD_OK;
}

/* Both enumerators report one device: the primary display, which Windows
 * names "Primary Display Driver"/"display" with a NULL GUID. */
static void enumerate_primary(uint32_t cb, uint32_t ctx, bool ex) {
  if (cb == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t desc = sab_guest_strdup("Primary Display Driver");
  uint32_t name = sab_guest_strdup("display");
  if (desc == 0 || name == 0) {
    g_eax = SAB_DDERR_OUTOFMEMORY;
    return;
  }
  /* LPDDENUMCALLBACKEXA adds the HMONITOR, NULL for the primary driver. */
  uint32_t args[5] = {0, desc, name, ctx, 0};
  sab_call_guest(cb, ex ? 5 : 4, args);
  sab_guest_free(desc);
  sab_guest_free(name);
  g_eax = SAB_DD_OK;
}

static void export_DirectDrawEnumerateA(void) { enumerate_primary(ARG(0), ARG(1), false); }

/* DirectDrawEnumerateExA(callback, context, flags): the game looks it up with
 * GetProcAddress and passes DDENUM_ATTACHEDSECONDARYDEVICES and friends;
 * there are no secondary devices to report. */
static void export_DirectDrawEnumerateExA(void) { enumerate_primary(ARG(0), ARG(1), true); }

static const struct sab_export ddraw_exports[] = {
    {"DDRAW.DLL", "DirectDrawCreateEx", 0, export_DirectDrawCreateEx, 4 * 4},
    {"DDRAW.DLL", "DirectDrawEnumerateA", 0, export_DirectDrawEnumerateA, 2 * 4},
    {"DDRAW.DLL", "DirectDrawEnumerateExA", 0, export_DirectDrawEnumerateExA, 3 * 4},
};

void sab_register_ddraw(void) {
  sab_register_exports(ddraw_exports,
                       sizeof(ddraw_exports) / sizeof(ddraw_exports[0]));
}
