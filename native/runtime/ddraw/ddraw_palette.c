/* IDirectDrawPalette and IDirectDrawClipper. Both keep all state in guest
 * memory (the object's extra bytes), so no host pointers leak into guest
 * structures. */
#include "ddraw_internal.h"

#include <string.h>

/* Palette object layout (after the 4-byte vtable pointer):
 *   +4  refs
 *   +8  caps flags
 *   +12 256 PALETTEENTRYs */
#define PAL_REFS 4u
#define PAL_FLAGS 8u
#define PAL_ENTRIES 12u
#define PAL_BYTES (PAL_ENTRIES + 256u * 4u)

static void palette_QueryInterface(void) {
  uint32_t riid = ARG(1), out = ARG(2);
  if (out == 0 || riid == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (sab_dd_iid_equal(riid, &SAB_IID_IUnknown) ||
      sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawPalette)) {
    ++*(uint32_t*)SAB_G2H(ARG(0) + PAL_REFS);
    sab_wr32(out, ARG(0));
    g_eax = SAB_DD_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = SAB_E_NOINTERFACE;
}

static void palette_AddRef(void) {
  uint32_t* refs = (uint32_t*)SAB_G2H(ARG(0) + PAL_REFS);
  g_eax = ++*refs;
}

static void palette_Release(void) {
  uint32_t* refs = (uint32_t*)SAB_G2H(ARG(0) + PAL_REFS);
  if (*refs > 0) --*refs;
  g_eax = *refs;
}

static void palette_GetCaps(void) {
  uint32_t out = ARG(1);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  sab_wr32(out, sab_rd32(ARG(0) + PAL_FLAGS));
  g_eax = SAB_DD_OK;
}

static void palette_GetEntries(void) {
  uint32_t base = ARG(2), count = ARG(3), entries = ARG(4);
  if (entries == 0 || base >= 256) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (count > 256 - base) count = 256 - base;
  memcpy(SAB_G2H(entries), SAB_G2H(ARG(0) + PAL_ENTRIES + base * 4), count * 4);
  g_eax = SAB_DD_OK;
}

static void palette_Initialize(void) {
  uint32_t flags = ARG(2), table = ARG(3);
  sab_wr32(ARG(0) + PAL_FLAGS, flags);
  if (table != 0) memcpy(SAB_G2H(ARG(0) + PAL_ENTRIES), SAB_G2H(table), 256 * 4);
  g_eax = SAB_DD_OK;
}

static void palette_SetEntries(void) {
  uint32_t start = ARG(2), count = ARG(3), entries = ARG(4);
  if (entries == 0 || start >= 256) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (count > 256 - start) count = 256 - start;
  memcpy(SAB_G2H(ARG(0) + PAL_ENTRIES + start * 4), SAB_G2H(entries), count * 4);
  g_eax = SAB_DD_OK;
}

static const struct sab_com_method palette_methods[SAB_PAL_METHOD_COUNT] = {
    [SAB_PAL_QUERYINTERFACE] = {"IDirectDrawPalette::QueryInterface",
                                palette_QueryInterface, 3 * 4},
    [SAB_PAL_ADDREF] = {"IDirectDrawPalette::AddRef", palette_AddRef, 4},
    [SAB_PAL_RELEASE] = {"IDirectDrawPalette::Release", palette_Release, 4},
    [SAB_PAL_GETCAPS] = {"IDirectDrawPalette::GetCaps", palette_GetCaps, 2 * 4},
    [SAB_PAL_GETENTRIES] = {"IDirectDrawPalette::GetEntries", palette_GetEntries, 5 * 4},
    [SAB_PAL_INITIALIZE] = {"IDirectDrawPalette::Initialize", palette_Initialize, 4 * 4},
    [SAB_PAL_SETENTRIES] = {"IDirectDrawPalette::SetEntries", palette_SetEntries, 5 * 4},
};

uint32_t sab_ddraw_create_palette(uint32_t flags, uint32_t entries_va,
                                  uint32_t* out_va) {
  static uint32_t cache;
  uint32_t vt = sab_ddraw_vtable(palette_methods, SAB_PAL_METHOD_COUNT, &cache);
  uint32_t obj = sab_ddraw_object_new(vt, PAL_BYTES);
  if (obj == 0) return SAB_DDERR_OUTOFMEMORY;
  sab_wr32(obj + PAL_REFS, 1);
  sab_wr32(obj + PAL_FLAGS, flags);
  if (entries_va != 0) {
    memcpy(SAB_G2H(obj + PAL_ENTRIES), SAB_G2H(entries_va), 256 * 4);
  } else {
    for (uint32_t i = 0; i < 256; ++i) {
      struct sab_dd_paletteentry e = {(uint8_t)i, (uint8_t)i, (uint8_t)i, 0};
      memcpy(SAB_G2H(obj + PAL_ENTRIES + i * 4), &e, 4);
    }
  }
  *out_va = obj;
  return SAB_DD_OK;
}

void sab_ddraw_palette_entries(uint32_t palette_obj, uint32_t out_argb[256],
                               bool* valid) {
  if (valid) *valid = false;
  if (palette_obj == 0) return;
  for (uint32_t i = 0; i < 256; ++i) {
    const struct sab_dd_paletteentry* e =
        (const struct sab_dd_paletteentry*)SAB_G2H(palette_obj + PAL_ENTRIES + i * 4);
    out_argb[i] = ((uint32_t)e->peFlags << 24) | ((uint32_t)e->peRed << 16) |
                  ((uint32_t)e->peGreen << 8) | e->peBlue;
    if (e->peFlags == 0) out_argb[i] |= 0xFF000000u;
  }
  if (valid) *valid = true;
}

/* ── Clipper ──────────────────────────────────────────────────────────── */
#define CLIP_REFS 4u
#define CLIP_HWND 8u
#define CLIP_FLAGS 12u
#define CLIP_HASLIST 16u
#define CLIP_BYTES 20u

static void clipper_QueryInterface(void) {
  uint32_t riid = ARG(1), out = ARG(2);
  if (out == 0 || riid == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (sab_dd_iid_equal(riid, &SAB_IID_IUnknown) ||
      sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawClipper)) {
    ++*(uint32_t*)SAB_G2H(ARG(0) + CLIP_REFS);
    sab_wr32(out, ARG(0));
    g_eax = SAB_DD_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = SAB_E_NOINTERFACE;
}

static void clipper_AddRef(void) {
  uint32_t* refs = (uint32_t*)SAB_G2H(ARG(0) + CLIP_REFS);
  g_eax = ++*refs;
}

static void clipper_Release(void) {
  uint32_t* refs = (uint32_t*)SAB_G2H(ARG(0) + CLIP_REFS);
  if (*refs > 0) --*refs;
  g_eax = *refs;
}

static void clipper_GetClipList(void) {
  uint32_t list = ARG(2), size = ARG(3);
  if (size == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (sab_rd32(ARG(0) + CLIP_HASLIST) == 0) {
    sab_wr32(size, 0);
    g_eax = SAB_DDERR_NOCLIPLIST;
    return;
  }
  /* One empty RGNDATA header describes the full client area. */
  uint32_t need = 32;
  if (list == 0) {
    sab_wr32(size, need);
    g_eax = SAB_DD_OK;
    return;
  }
  if (sab_rd32(size) < need) {
    sab_wr32(size, need);
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  memset(SAB_G2H(list), 0, need);
  sab_wr32(list + 8, 0); /* rdh.nCount */
  sab_wr32(size, need);
  g_eax = SAB_DD_OK;
}

static void clipper_GetHWnd(void) {
  uint32_t out = ARG(1);
  if (out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t hwnd = sab_rd32(ARG(0) + CLIP_HWND);
  sab_wr32(out, hwnd);
  g_eax = hwnd != 0 ? SAB_DD_OK : SAB_DDERR_NOHWND;
}

static void clipper_Initialize(void) {
  g_eax = SAB_DD_OK;
}

static void clipper_IsClipListChanged(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  g_eax = SAB_DD_OK;
}

static void clipper_SetClipList(void) {
  sab_wr32(ARG(0) + CLIP_HASLIST, ARG(1) != 0 ? 1u : 0u);
  g_eax = SAB_DD_OK;
}

static void clipper_SetHWnd(void) {
  uint32_t hwnd = ARG(2);
  sab_wr32(ARG(0) + CLIP_HWND, hwnd);
  g_eax = SAB_DD_OK;
}

static const struct sab_com_method clipper_methods[SAB_CLIP_METHOD_COUNT] = {
    [SAB_CLIP_QUERYINTERFACE] = {"IDirectDrawClipper::QueryInterface",
                                 clipper_QueryInterface, 3 * 4},
    [SAB_CLIP_ADDREF] = {"IDirectDrawClipper::AddRef", clipper_AddRef, 4},
    [SAB_CLIP_RELEASE] = {"IDirectDrawClipper::Release", clipper_Release, 4},
    [SAB_CLIP_GETCLIPLIST] = {"IDirectDrawClipper::GetClipList", clipper_GetClipList,
                              4 * 4},
    [SAB_CLIP_GETHWND] = {"IDirectDrawClipper::GetHWnd", clipper_GetHWnd, 2 * 4},
    [SAB_CLIP_INITIALIZE] = {"IDirectDrawClipper::Initialize", clipper_Initialize,
                             3 * 4},
    [SAB_CLIP_ISCLIPLISTCHANGED] = {"IDirectDrawClipper::IsClipListChanged",
                                    clipper_IsClipListChanged, 2 * 4},
    [SAB_CLIP_SETCLIPLIST] = {"IDirectDrawClipper::SetClipList", clipper_SetClipList,
                              3 * 4},
    [SAB_CLIP_SETHWND] = {"IDirectDrawClipper::SetHWnd", clipper_SetHWnd, 3 * 4},
};

uint32_t sab_ddraw_create_clipper(uint32_t flags, uint32_t* out_va) {
  static uint32_t cache;
  uint32_t vt = sab_ddraw_vtable(clipper_methods, SAB_CLIP_METHOD_COUNT, &cache);
  uint32_t obj = sab_ddraw_object_new(vt, CLIP_BYTES);
  if (obj == 0) return SAB_DDERR_OUTOFMEMORY;
  sab_wr32(obj + CLIP_REFS, 1);
  sab_wr32(obj + CLIP_FLAGS, flags);
  *out_va = obj;
  return SAB_DD_OK;
}
