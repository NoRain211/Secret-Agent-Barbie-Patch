/* KERNEL32 process/system/module/TLS/critical-section/SEH tests. */
#include "test_common.h"

static uint32_t g_filter_calls;
static uint32_t g_filter_arg;

static void fake_filter(void) {
  g_filter_calls++;
  g_filter_arg = ARG(0);
  g_eax = 1;
}

static void test_startup_sequence(void) {
  SAB_CHECK(sab_test_call(k32("GetVersion"), 0) == 0x08930005u);

  uint32_t heap = sab_test_call(k32("HeapCreate"), 3, 1u, 0x1000u, 0u);
  SAB_CHECK(heap != 0);

  uint32_t tls = sab_test_call(k32("TlsAlloc"), 0);
  SAB_CHECK(tls < 64);

  uint32_t cmdline = sab_test_call(k32("GetCommandLineA"), 0);
  SAB_CHECK(strcmp(guest_cstr(cmdline), "C:\\SecretAgent\\SecretAgent.exe") == 0);

  uint32_t env = sab_test_call(k32("GetEnvironmentStringsW"), 0);
  SAB_CHECK(env != 0);
  SAB_CHECK(sab_rd16(env) != 0 || sab_rd16(env + 2) != 0);

  uint32_t info = alloc_guest(68, 4);
  sab_test_call(k32("GetStartupInfoA"), 1, info);
  SAB_CHECK(sab_rd32(info + 0) == 68);
  SAB_CHECK((sab_rd32(info + 44) & 1u) != 0);
  SAB_CHECK(sab_rd16(info + 48) == 1);
  SAB_CHECK(sab_rd32(info + 56) != 0);

  uint32_t in = sab_test_call(k32("GetStdHandle"), 1, (uint32_t)-10);
  uint32_t out = sab_test_call(k32("GetStdHandle"), 1, (uint32_t)-11);
  uint32_t err = sab_test_call(k32("GetStdHandle"), 1, (uint32_t)-12);
  SAB_CHECK(in != 0 && out != 0 && err != 0);
  SAB_CHECK(in != out && out != err);
  SAB_CHECK(sab_test_call(k32("GetFileType"), 1, out) == 2);

  SAB_CHECK(sab_test_call(k32("GetModuleHandleA"), 1, 0) == 0x00400000u);

  uint32_t name = alloc_guest(260, 1);
  uint32_t n = sab_test_call(k32("GetModuleFileNameA"), 3, 0u, name, 260u);
  SAB_CHECK(n == strlen("C:\\SecretAgent\\SecretAgent.exe"));
  SAB_CHECK(strcmp(guest_cstr(name), "C:\\SecretAgent\\SecretAgent.exe") == 0);

  SAB_CHECK(sab_test_call(k32("SetHandleCount"), 1, 64u) == 64);

  uint32_t acp = sab_test_call(k32("GetACP"), 0);
  uint32_t oem = sab_test_call(k32("GetOEMCP"), 0);
  SAB_CHECK(acp == 1252);
  SAB_CHECK(oem == 437);

  SAB_CHECK(sab_test_call(k32("GetCurrentProcess"), 0) == 0xFFFFFFFFu);
  SAB_CHECK(sab_test_call(k32("GetCurrentThreadId"), 0) == 1);
}

static void test_version_ex(void) {
  uint32_t info = alloc_guest(148, 4);
  sab_wr32(info, 148);
  SAB_CHECK(sab_test_call(k32("GetVersionExA"), 1, info) == 1);
  SAB_CHECK(sab_rd32(info + 4) == 5);
  SAB_CHECK(sab_rd32(info + 8) == 0);
  SAB_CHECK(sab_rd32(info + 12) == 2195);
  SAB_CHECK(sab_rd32(info + 16) == 2);
  SAB_CHECK(strcmp(guest_cstr(info + 20), "Service Pack 2") == 0);

  uint32_t ex = alloc_guest(156, 4);
  sab_wr32(ex, 156);
  SAB_CHECK(sab_test_call(k32("GetVersionExA"), 1, ex) == 1);
  SAB_CHECK(sab_rd16(ex + 148) == 2);

  uint32_t bad = alloc_guest(16, 4);
  sab_wr32(bad, 16);
  SAB_CHECK(sab_test_call(k32("GetVersionExA"), 1, bad) == 0);
}

static void test_tls(void) {
  uint32_t array = sab_rd32(g_fs_base + 0x2C);
  SAB_CHECK(array != 0);

  uint32_t a = sab_test_call(k32("TlsAlloc"), 0);
  SAB_CHECK(a < 64);
  SAB_CHECK(sab_test_call(k32("TlsGetValue"), 1, a) == 0);
  SAB_CHECK(sab_test_call(k32("TlsSetValue"), 2, a, 0x12345678u) == 1);
  SAB_CHECK(sab_test_call(k32("TlsGetValue"), 1, a) == 0x12345678u);
  SAB_CHECK(sab_rd32(array + a * 4u) == 0x12345678u);

  uint32_t b = sab_test_call(k32("TlsAlloc"), 0);
  SAB_CHECK(b < 64 && b != a);
  SAB_CHECK(sab_test_call(k32("TlsSetValue"), 2, b, 0u) == 1);
  SAB_CHECK(sab_test_call(k32("TlsGetValue"), 1, b) == 0);

  SAB_CHECK(sab_test_call(k32("TlsGetValue"), 1, 1000u) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 87u);
  SAB_CHECK(sab_test_call(k32("TlsSetValue"), 2, 1000u, 0u) == 0);
}

static void test_critical_sections(void) {
  uint32_t cs = alloc_guest(24, 4);
  sab_test_call(k32("InitializeCriticalSection"), 1, cs);
  SAB_CHECK(sab_rd32(cs + 4) == 0xFFFFFFFFu);
  SAB_CHECK(sab_rd32(cs + 8) == 0);
  SAB_CHECK(sab_rd32(cs + 12) == 0);

  sab_test_call(k32("EnterCriticalSection"), 1, cs);
  SAB_CHECK(sab_rd32(cs + 4) == 0);
  SAB_CHECK(sab_rd32(cs + 8) == 1);
  SAB_CHECK(sab_rd32(cs + 12) == 1);

  sab_test_call(k32("EnterCriticalSection"), 1, cs);
  SAB_CHECK(sab_rd32(cs + 4) == 1);
  SAB_CHECK(sab_rd32(cs + 8) == 2);

  sab_test_call(k32("LeaveCriticalSection"), 1, cs);
  SAB_CHECK(sab_rd32(cs + 8) == 1);
  SAB_CHECK(sab_rd32(cs + 4) == 0);

  sab_test_call(k32("LeaveCriticalSection"), 1, cs);
  SAB_CHECK(sab_rd32(cs + 4) == 0xFFFFFFFFu);
  SAB_CHECK(sab_rd32(cs + 8) == 0);
  SAB_CHECK(sab_rd32(cs + 12) == 0);

  sab_test_call(k32("DeleteCriticalSection"), 1, cs);
  SAB_CHECK(sab_rd32(cs + 4) == 0);
}

static void test_interlocked(void) {
  uint32_t v = alloc_guest(4, 4);
  sab_wr32(v, 5);
  SAB_CHECK(sab_test_call(k32("InterlockedIncrement"), 1, v) == 6);
  SAB_CHECK(sab_rd32(v) == 6);
  SAB_CHECK(sab_test_call(k32("InterlockedDecrement"), 1, v) == 5);
  SAB_CHECK(sab_rd32(v) == 5);
  SAB_CHECK(sab_test_call(k32("InterlockedExchange"), 2, v, 99u) == 5);
  SAB_CHECK(sab_rd32(v) == 99);
}

static void test_is_bad(void) {
  SAB_CHECK(sab_test_call(k32("IsBadReadPtr"), 2, 0u, 1u) == 1);
  SAB_CHECK(sab_test_call(k32("IsBadReadPtr"), 2, 0u, 0u) == 0);
  SAB_CHECK(sab_test_call(k32("IsBadReadPtr"), 2, 0x1000u, 4u) == 1);

  uint32_t p = alloc_guest(64, 4);
  SAB_CHECK(sab_test_call(k32("IsBadReadPtr"), 2, p, 64u) == 0);
  SAB_CHECK(sab_test_call(k32("IsBadWritePtr"), 2, p, 64u) == 0);
  SAB_CHECK(sab_test_call(k32("IsBadWritePtr"), 2, 0u, 4u) == 1);

  SAB_CHECK(sab_test_call(k32("IsBadCodePtr"), 1, 0x00401000u) == 0);
  SAB_CHECK(sab_test_call(k32("IsBadCodePtr"), 1, 0x00001000u) == 1);
}

static void test_system_info(void) {
  uint32_t si = alloc_guest(36, 4);
  sab_test_call(k32("GetSystemInfo"), 1, si);
  SAB_CHECK(sab_rd32(si + 4) == 4096);
  SAB_CHECK(sab_rd32(si + 8) == 0x00010000u);
  SAB_CHECK(sab_rd32(si + 20) == 1);
  SAB_CHECK(sab_rd32(si + 28) == 0x10000u);
  SAB_CHECK(sab_rd16(si + 32) == 6);

  uint32_t mem = alloc_guest(32, 4);
  sab_test_call(k32("GlobalMemoryStatus"), 1, mem);
  SAB_CHECK(sab_rd32(mem + 0) == 32);
  SAB_CHECK(sab_rd32(mem + 8) == 256u * 1024u * 1024u);
  SAB_CHECK(sab_rd32(mem + 4) > 0);
}

static void test_time(void) {
  uint32_t freq = alloc_guest(8, 8);
  SAB_CHECK(sab_test_call(k32("QueryPerformanceFrequency"), 1, freq) == 1);
  SAB_CHECK(sab_rd32(freq) == 10000000u);
  SAB_CHECK(sab_rd32(freq + 4) == 0);

  uint32_t c1 = alloc_guest(8, 8);
  uint32_t c2 = alloc_guest(8, 8);
  SAB_CHECK(sab_test_call(k32("QueryPerformanceCounter"), 1, c1) == 1);
  sab_test_call(k32("Sleep"), 1, 2u);
  SAB_CHECK(sab_test_call(k32("QueryPerformanceCounter"), 1, c2) == 1);
  uint64_t a = ((uint64_t)sab_rd32(c1 + 4) << 32) | sab_rd32(c1);
  uint64_t b = ((uint64_t)sab_rd32(c2 + 4) << 32) | sab_rd32(c2);
  SAB_CHECK(b > a);

  uint32_t t0 = sab_test_call(winmm("timeGetTime"), 0);
  sab_test_call(k32("Sleep"), 1, 3u);
  uint32_t t1 = sab_test_call(winmm("timeGetTime"), 0);
  SAB_CHECK(t1 >= t0);
  SAB_CHECK(t1 - t0 >= 2);

  uint32_t st = alloc_guest(16, 2);
  sab_test_call(k32("GetSystemTime"), 1, st);
  SAB_CHECK(sab_rd16(st) >= 2020);
  SAB_CHECK(sab_rd16(st + 2) >= 1 && sab_rd16(st + 2) <= 12);

  uint32_t lt = alloc_guest(16, 2);
  sab_test_call(k32("GetLocalTime"), 1, lt);
  SAB_CHECK(sab_rd16(lt) >= 2020);

  uint32_t tz = alloc_guest(172, 4);
  uint32_t id = sab_test_call(k32("GetTimeZoneInformation"), 1, tz);
  SAB_CHECK(id <= 2);
  SAB_CHECK(sab_rd16(tz + 4) != 0);
  int32_t bias = (int32_t)sab_rd32(tz);
  SAB_CHECK(bias > -1440 && bias < 1440);
}

/* GetProcAddress round trip through a newly registered export. */
static void fake_proc(void) { g_eax = 123; }

static void test_modules(void) {
  uint32_t exe = sab_test_call(k32("GetModuleHandleA"), 1, guest_str("kernel32.dll"));
  SAB_CHECK(exe != 0);
  SAB_CHECK(exe == sab_test_call(k32("GetModuleHandleA"), 1, guest_str("KERNEL32")));

  SAB_CHECK(sab_test_call(k32("GetModuleHandleA"), 1, guest_str("nope.dll")) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 126u);

  uint32_t lib = sab_test_call(k32("LoadLibraryA"), 1, guest_str("ADVAPI32.DLL"));
  SAB_CHECK(lib != 0);
  uint32_t proc = sab_test_call(k32("GetProcAddress"), 2, lib, guest_str("RegOpenKeyExA"));
  SAB_CHECK(proc == advapi("RegOpenKeyExA"));
  SAB_CHECK(sab_test_call(k32("GetProcAddress"), 2, lib, guest_str("NoSuchProc")) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 127u);
  SAB_CHECK(sab_test_call(k32("FreeLibrary"), 1, lib) == 1);

  uint32_t path = alloc_guest(80, 1);
  uint32_t n = sab_test_call(k32("GetModuleFileNameA"), 3, lib, path, 80u);
  SAB_CHECK(n > 0);
  SAB_CHECK(strstr(guest_cstr(path), "ADVAPI32.DLL") != NULL);

  /* GetProcAddress round trip through a newly registered export. */
  struct sab_export entry = {"KERNEL32.DLL", "Kernel32TestEntry", 0, fake_proc, 0};
  sab_register_exports(&entry, 1);
  uint32_t k32mod = sab_test_call(k32("GetModuleHandleA"), 1, guest_str("KERNEL32.DLL"));
  uint32_t found = sab_test_call(k32("GetProcAddress"), 2, k32mod,
                                 guest_str("Kernel32TestEntry"));
  SAB_CHECK(found != 0);
  SAB_CHECK(found == sab_lookup_export("KERNEL32.DLL", "Kernel32TestEntry", 0));

  /* Ordinal lookup path. */
  struct sab_export ordinal_export = {"DSOUND.DLL", NULL, 42, fake_proc, 0};
  sab_register_exports(&ordinal_export, 1);
  uint32_t ds = sab_test_call(k32("LoadLibraryA"), 1, guest_str("DSOUND.DLL"));
  SAB_CHECK(ds != 0);
  SAB_CHECK(sab_test_call(k32("GetProcAddress"), 2, ds, 42u) != 0);
}

static void test_format_message(void) {
  uint32_t buf = alloc_guest(256, 1);
  uint32_t n = sab_test_call(k32("FormatMessageA"), 7,
                             (uint32_t)(0x1000u | 0x200u), 0u, 2u, 0u, buf, 256u, 0u);
  SAB_CHECK(n > 0);
  SAB_CHECK(strcmp(guest_cstr(buf),
                   "The system cannot find the file specified.\r\n") == 0);

  uint32_t out_ptr = alloc_guest(4, 4);
  sab_wr32(out_ptr, 0);
  uint32_t src = guest_str("hello");
  n = sab_test_call(k32("FormatMessageA"), 7,
                    (uint32_t)(0x400u | 0x100u | 0x200u), src, 0u, 0u, out_ptr, 0u, 0u);
  SAB_CHECK(n == 5);
  uint32_t allocated = sab_rd32(out_ptr);
  SAB_CHECK(allocated != 0);
  SAB_CHECK(strcmp(guest_cstr(allocated), "hello") == 0);

  SAB_CHECK(sab_test_call(k32("FormatMessageA"), 7, 0x1000u, 0u, 999999u, 0u, buf, 256u,
                          0u) == 0);
}

static void test_unhandled_filter(void) {
  uint32_t filter_va = sab_register_host_fn("test_filter", fake_filter, 4);
  uint32_t old = sab_test_call(k32("SetUnhandledExceptionFilter"), 1, filter_va);
  SAB_CHECK(old == 0);
  SAB_CHECK(g_unhandled_exception_filter == filter_va);

  uint32_t info = alloc_guest(16, 4);
  g_filter_calls = 0;
  SAB_CHECK(sab_test_call(k32("UnhandledExceptionFilter"), 1, info) == 1);
  SAB_CHECK(g_filter_calls == 1);
  SAB_CHECK(g_filter_arg == info);

  old = sab_test_call(k32("SetUnhandledExceptionFilter"), 1, 0u);
  SAB_CHECK(old == filter_va);
  SAB_CHECK(sab_test_call(k32("UnhandledExceptionFilter"), 1, info) == 1);
}

static void test_rtl_unwind(void) {
  uint32_t saved = sab_rd32(g_fs_base);
  sab_test_call(k32("RtlUnwind"), 4, 0xDEADBEEFu, 0u, 0u, 0u);
  SAB_CHECK(sab_rd32(g_fs_base) == 0xDEADBEEFu);
  sab_wr32(g_fs_base, saved);
}

int main(void) {
  test_init();
  test_startup_sequence();
  test_version_ex();
  test_tls();
  test_critical_sections();
  test_interlocked();
  test_is_bad();
  test_system_info();
  test_time();
  test_modules();
  test_format_message();
  test_unhandled_filter();
  test_rtl_unwind();
  return 0;
}
