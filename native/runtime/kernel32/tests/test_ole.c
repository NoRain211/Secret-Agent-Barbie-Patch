/* OLE32 CoCreateInstance routing and WINMM timeGetTime. */
#include "test_common.h"

#define S_OK 0x00000000u
#define S_FALSE 0x00000001u
#define CLASS_E_NOAGGREGATION 0x80040110u
#define REGDB_E_CLASSNOTREG 0x80040154u
#define E_POINTER 0x80004003u

static uint32_t g_ddraw_args[4];
static uint32_t g_ddraw_calls;
static uint32_t g_dsound_args[3];
static uint32_t g_dsound_calls;
static uint32_t g_dinput_args[4];
static uint32_t g_dinput_calls;

static void fake_ddraw_create(void) {
  g_ddraw_calls++;
  for (int i = 0; i < 4; ++i) g_ddraw_args[i] = ARG(i);
  sab_wr32(g_ddraw_args[1], 0x12345678u);
  g_eax = 0xDEADBEEFu;
}

static void fake_dsound_create(void) {
  g_dsound_calls++;
  for (int i = 0; i < 3; ++i) g_dsound_args[i] = ARG(i);
  sab_wr32(g_dsound_args[1], 0x87654321u);
  g_eax = 0x00000007u;
}

static void fake_dinput_create(void) {
  g_dinput_calls++;
  for (int i = 0; i < 4; ++i) g_dinput_args[i] = ARG(i);
  sab_wr32(g_dinput_args[2], 0x55555555u);
  g_eax = 0x00000009u;
}

static uint32_t g_amstream_args[2];
static uint32_t g_amstream_calls;

static void fake_amstream_create(void) {
  g_amstream_calls++;
  for (int i = 0; i < 2; ++i) g_amstream_args[i] = ARG(i);
  sab_wr32(g_amstream_args[1], 0x0A0A0A0Au);
  g_eax = S_OK;
}

static uint32_t make_guid(uint32_t a, uint16_t b, uint16_t c, const uint8_t d[8]) {
  uint32_t va = alloc_guest(16, 4);
  sab_wr32(va, a);
  sab_wr16(va + 4, b);
  sab_wr16(va + 6, c);
  for (int i = 0; i < 8; ++i) sab_wr8(va + 8 + (uint32_t)i, d[i]);
  return va;
}

static void test_coinitialize(void) {
  SAB_CHECK(sab_test_call(ole32("CoInitialize"), 1, 0u) == S_OK);
  SAB_CHECK(sab_test_call(ole32("CoInitialize"), 1, 0u) == S_FALSE);
  sab_test_call(ole32("CoUninitialize"), 0);
  sab_test_call(ole32("CoUninitialize"), 0);
  SAB_CHECK(sab_test_call(ole32("CoInitialize"), 1, 0u) == S_OK);
  sab_test_call(ole32("CoUninitialize"), 0);
}

static void test_cocreate(void) {
  struct sab_export exports[] = {
      {"DDRAW.DLL", "DirectDrawCreateEx", 0, fake_ddraw_create, 16},
      {"DSOUND.DLL", NULL, 1, fake_dsound_create, 12},
      {"DINPUT.DLL", "DirectInputCreateA", 0, fake_dinput_create, 16},
  };
  sab_register_exports(exports, 3);

  const uint8_t dd7[8] = {0x9C, 0xFE, 0x00, 0xC0, 0x4F, 0xC2, 0x98, 0x63};
  const uint8_t iid[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
  uint32_t clsid = make_guid(0x3C305196u, 0x50DB, 0x11D3, dd7);
  uint32_t riid = make_guid(0x15E65EC0u, 0x3B9C, 0x11D2, iid);
  uint32_t ppv = alloc_guest(4, 4);
  sab_wr32(ppv, 0);

  g_ddraw_calls = 0;
  uint32_t hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0u, 1u, riid, ppv);
  SAB_CHECK(hr == 0xDEADBEEFu);
  SAB_CHECK(g_ddraw_calls == 1);
  SAB_CHECK(g_ddraw_args[0] == 0);
  SAB_CHECK(g_ddraw_args[1] == ppv);
  SAB_CHECK(g_ddraw_args[2] == riid);
  SAB_CHECK(g_ddraw_args[3] == 0);
  SAB_CHECK(sab_rd32(ppv) == 0x12345678u);

  const uint8_t ds[8] = {0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
  clsid = make_guid(0x47D4D946u, 0x62E8, 0x11CF, ds);
  sab_wr32(ppv, 0);
  g_dsound_calls = 0;
  hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0u, 1u, riid, ppv);
  SAB_CHECK(hr == 7u);
  SAB_CHECK(g_dsound_calls == 1);
  SAB_CHECK(g_dsound_args[0] == 0);
  SAB_CHECK(g_dsound_args[1] == ppv);
  SAB_CHECK(sab_rd32(ppv) == 0x87654321u);

  const uint8_t di[8] = {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
  clsid = make_guid(0x25E609E0u, 0xB259, 0x11CF, di);
  sab_wr32(ppv, 0);
  g_dinput_calls = 0;
  hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0u, 1u, riid, ppv);
  SAB_CHECK(hr == 9u);
  SAB_CHECK(g_dinput_calls == 1);
  SAB_CHECK(g_dinput_args[0] == 0x00400000u);
  SAB_CHECK(g_dinput_args[1] == 0x0700u);
  SAB_CHECK(g_dinput_args[2] == ppv);
  SAB_CHECK(g_dinput_args[3] == 0);
  SAB_CHECK(sab_rd32(ppv) == 0x55555555u);

  /* CLSID_AMMultiMediaStream {49C47CE5-9BA4-11D0-8212-00C04FC32C45}: not
   * registered until runtime/video provides SAB_AMSTREAM. */
  const uint8_t amms[8] = {0x82, 0x12, 0x00, 0xC0, 0x4F, 0xC3, 0x2C, 0x45};
  clsid = make_guid(0x49C47CE5u, 0x9BA4, 0x11D0, amms);
  sab_wr32(ppv, 0xFFFFFFFFu);
  hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0u, 1u, riid, ppv);
  SAB_CHECK(hr == REGDB_E_CLASSNOTREG);
  SAB_CHECK(sab_rd32(ppv) == 0);
  struct sab_export amstream = {"SAB_AMSTREAM", "CreateAMMultiMediaStream", 0,
                                fake_amstream_create, 8};
  sab_register_exports(&amstream, 1);
  g_amstream_calls = 0;
  hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0u, 1u, riid, ppv);
  SAB_CHECK(hr == S_OK);
  SAB_CHECK(g_amstream_calls == 1);
  SAB_CHECK(g_amstream_args[0] == riid);
  SAB_CHECK(g_amstream_args[1] == ppv);
  SAB_CHECK(sab_rd32(ppv) == 0x0A0A0A0Au);

  /* Unknown class. */
  const uint8_t unknown[8] = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA};
  clsid = make_guid(0x11111111u, 0x2222, 0x3333, unknown);
  sab_wr32(ppv, 0xFFFFFFFFu);
  hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0u, 1u, riid, ppv);
  SAB_CHECK(hr == REGDB_E_CLASSNOTREG);
  SAB_CHECK(sab_rd32(ppv) == 0);

  /* Aggregation is refused before the class is looked up. */
  clsid = make_guid(0x3C305196u, 0x50DB, 0x11D3, dd7);
  sab_wr32(ppv, 0);
  g_ddraw_calls = 0;
  hr = sab_test_call(ole32("CoCreateInstance"), 5, clsid, 0x1234u, 1u, riid, ppv);
  SAB_CHECK(hr == CLASS_E_NOAGGREGATION);
  SAB_CHECK(g_ddraw_calls == 0);

  SAB_CHECK(sab_test_call(ole32("CoCreateInstance"), 5, 0u, 0u, 1u, riid, ppv) ==
            E_POINTER);
}

static void test_time_get_time(void) {
  uint32_t a = sab_test_call(winmm("timeGetTime"), 0);
  SAB_CHECK(a < 100000u);
  sab_test_call(k32("Sleep"), 1, 2u);
  uint32_t b = sab_test_call(winmm("timeGetTime"), 0);
  SAB_CHECK(b >= a);
  SAB_CHECK(b - a >= 1);
}

int main(void) {
  test_init();
  test_coinitialize();
  test_cocreate();
  test_time_get_time();
  return 0;
}
