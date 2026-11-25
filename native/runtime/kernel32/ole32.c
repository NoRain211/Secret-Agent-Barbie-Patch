/* WINMM timeGetTime and the OLE32 COM entry points.
 *
 * The game only asks CoCreateInstance for DirectDraw/DirectSound/DirectInput
 * style classes (and CLSID_AMMultiMediaStream). Those are handed to the
 * module that owns the class through the export dispatcher, so this file
 * needs no knowledge of their implementations.
 */
#include "internal.h"

#define S_OK 0x00000000u
#define S_FALSE 0x00000001u
#define E_POINTER 0x80004003u
#define E_INVALIDARG 0x80070057u
#define CLASS_E_NOAGGREGATION 0x80040110u
#define CLASS_E_CLASSNOTAVAILABLE 0x80040111u
#define REGDB_E_CLASSNOTREG 0x80040154u

#define WINMM_VERSION_7 0x0700u

struct guid {
  uint32_t a;
  uint16_t b;
  uint16_t c;
  uint8_t d[8];
};

static const struct guid CLSID_DirectDraw = {
    0xD7B70EE0u, 0x4340, 0x11CF,
    {0xB0, 0x63, 0x00, 0x20, 0xAF, 0xC1, 0xDE, 0x1C}};
static const struct guid CLSID_DirectDraw7 = {
    0x3C305196u, 0x50DB, 0x11D3,
    {0x9C, 0xFE, 0x00, 0xC0, 0x4F, 0xC2, 0x98, 0x63}};
static const struct guid CLSID_DirectSound = {
    0x47D4D946u, 0x62E8, 0x11CF,
    {0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
static const struct guid CLSID_DirectInput = {
    0x25E609E0u, 0xB259, 0x11CF,
    {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
static const struct guid CLSID_DirectInput7 = {
    0x9A4CB684u, 0x236D, 0x11D3,
    {0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE}};
static const struct guid CLSID_AMMultiMediaStream = {
    0x49C47CE5u, 0x9BA4, 0x11D0,
    {0x82, 0x12, 0x00, 0xC0, 0x4F, 0xC3, 0x2C, 0x45}};

static bool guid_equal(uint32_t va, const struct guid* g) {
  struct guid tmp;
  memcpy(&tmp, SAB_G2H(va), sizeof(tmp));
  return tmp.a == g->a && tmp.b == g->b && tmp.c == g->c &&
         memcmp(tmp.d, g->d, sizeof(tmp.d)) == 0;
}

static uint32_t call_create(uint32_t va, int nargs, const uint32_t* args) {
  if (va == 0) return CLASS_E_CLASSNOTAVAILABLE;
  return sab_call_guest(va, nargs, args);
}

static uint32_t dispatch_clsid(uint32_t rclsid, uint32_t pUnkOuter, uint32_t riid,
                               uint32_t ppv) {
  if (guid_equal(rclsid, &CLSID_DirectDraw) ||
      guid_equal(rclsid, &CLSID_DirectDraw7)) {
    uint32_t va = sab_lookup_export("DDRAW.DLL", "DirectDrawCreateEx", 0);
    uint32_t args[4] = {0, ppv, riid, pUnkOuter};
    return call_create(va, 4, args);
  }
  if (guid_equal(rclsid, &CLSID_DirectSound)) {
    /* DSOUND exports DirectSoundCreate by ordinal 1. */
    uint32_t va = sab_lookup_export("DSOUND.DLL", NULL, 1);
    uint32_t args[3] = {0, ppv, pUnkOuter};
    return call_create(va, 3, args);
  }
  if (guid_equal(rclsid, &CLSID_DirectInput) ||
      guid_equal(rclsid, &CLSID_DirectInput7)) {
    uint32_t va = sab_lookup_export("DINPUT.DLL", "DirectInputCreateA", 0);
    uint32_t args[4] = {0x00400000u, WINMM_VERSION_7, ppv, pUnkOuter};
    return call_create(va, 4, args);
  }
  if (guid_equal(rclsid, &CLSID_AMMultiMediaStream)) {
    /* runtime/video registers SAB_AMSTREAM!CreateAMMultiMediaStream(riid, ppv)
     * (stdcall, 8 bytes): it writes the requested interface of a new
     * AMMultiMediaStream object to ppv and returns an HRESULT. */
    uint32_t va = sab_lookup_export("SAB_AMSTREAM", "CreateAMMultiMediaStream", 0);
    if (va == 0) return REGDB_E_CLASSNOTREG;
    uint32_t args[2] = {riid, ppv};
    return sab_call_guest(va, 2, args);
  }
  return REGDB_E_CLASSNOTREG;
}

static unsigned g_com_initialised;

void k32_CoInitialize(void) {
  if (g_com_initialised > 0) {
    ++g_com_initialised;
    g_eax = S_FALSE;
    return;
  }
  g_com_initialised = 1;
  g_eax = S_OK;
}

void k32_CoUninitialize(void) {
  if (g_com_initialised > 0) --g_com_initialised;
}

void k32_CoCreateInstance(void) {
  uint32_t rclsid = ARG(0);
  uint32_t pUnkOuter = ARG(1);
  uint32_t riid = ARG(3);
  uint32_t ppv = ARG(4);
  if (rclsid == 0 || riid == 0 || ppv == 0) {
    g_eax = E_POINTER;
    return;
  }
  sab_wr32(ppv, 0);
  if (pUnkOuter != 0) {
    g_eax = CLASS_E_NOAGGREGATION;
    return;
  }
  g_eax = dispatch_clsid(rclsid, pUnkOuter, riid, ppv);
}

/* ── WINMM ────────────────────────────────────────────────────────────── */
void k32_timeGetTime(void) {
  static uint64_t start_ns;
  static bool started;
  if (!started) {
    start_ns = k32_now_ns();
    started = true;
  }
  g_eax = (uint32_t)((k32_now_ns() - start_ns) / 1000000ull);
}
