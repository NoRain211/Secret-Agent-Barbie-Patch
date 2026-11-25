/* KERNEL32 process, system, module, TLS, SEH and formatting bridges. */
#include "internal.h"

#include <errno.h>
#include <sched.h>
#include <stdlib.h>
#include <time.h>

uint32_t g_k32_last_error;

void k32_set_last_error(uint32_t error) { g_k32_last_error = error; }

uint64_t k32_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* ── Last error ────────────────────────────────────────────────────────── */
void k32_GetLastError(void) { g_eax = g_k32_last_error; }

void k32_SetLastError(void) { g_k32_last_error = ARG(0); }

/* ── Version ───────────────────────────────────────────────────────────── */
void k32_GetVersion(void) {
  /* Windows 2000, build 2195: major 5, minor 0, platform NT. */
  g_eax = 0x08930005u;
}

void k32_GetVersionExA(void) {
  uint32_t info = ARG(0);
  if (info == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t size = sab_rd32(info);
  if (size < 148) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  uint32_t fill = size < 156 ? size : 156;
  memset(SAB_G2H(info), 0, fill);
  sab_wr32(info + 0, size);
  sab_wr32(info + 4, 5);       /* major */
  sab_wr32(info + 8, 0);       /* minor */
  sab_wr32(info + 12, 2195);   /* build */
  sab_wr32(info + 16, VER_PLATFORM_WIN32_NT);
  k32_copy_to_guest(info + 20, "Service Pack 2", 128);
  if (fill >= 156) {
    sab_wr16(info + 148, 2); /* wServicePackMajor */
    sab_wr16(info + 150, 0);
    sab_wr16(info + 152, 0);
    sab_wr8(info + 154, 1); /* VER_NT_WORKSTATION */
    sab_wr8(info + 155, 0);
  }
  g_eax = 1;
}

/* ── Modules ───────────────────────────────────────────────────────────── */
#define EXE_HANDLE 0x00400000u
#define MODULE_HANDLE_BASE 0x10000000u

struct module_entry {
  const char* name;
  uint32_t handle;
};

static const struct module_entry g_known_modules[] = {
    {"KERNEL32.DLL", MODULE_HANDLE_BASE + 0x0000},
    {"ADVAPI32.DLL", MODULE_HANDLE_BASE + 0x1000},
    {"USER32.DLL", MODULE_HANDLE_BASE + 0x2000},
    {"GDI32.DLL", MODULE_HANDLE_BASE + 0x3000},
    {"OLE32.DLL", MODULE_HANDLE_BASE + 0x4000},
    {"WINMM.DLL", MODULE_HANDLE_BASE + 0x5000},
    {"DDRAW.DLL", MODULE_HANDLE_BASE + 0x6000},
    {"DSOUND.DLL", MODULE_HANDLE_BASE + 0x7000},
    {"DINPUT.DLL", MODULE_HANDLE_BASE + 0x8000},
    {"SECRETAGENT.EXE", EXE_HANDLE},
};

static void normalise_module_name(const char* name, char* out, size_t cap) {
  const char* base = name;
  for (const char* p = name; *p; ++p) {
    if (*p == '\\' || *p == '/') base = p + 1;
  }
  size_t len = strlen(base);
  if (len >= cap) len = cap - 1;
  for (size_t i = 0; i < len; ++i) {
    char c = base[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - ('a' - 'A'));
    out[i] = c;
  }
  out[len] = '\0';
  if (strchr(out, '.') == NULL && len + 4 < cap) {
    memcpy(out + len, ".DLL", 5);
  }
}

static const struct module_entry* find_module(const char* name) {
  char norm[64];
  normalise_module_name(name, norm, sizeof(norm));
  for (size_t i = 0; i < sizeof(g_known_modules) / sizeof(g_known_modules[0]); ++i) {
    if (strcmp(g_known_modules[i].name, norm) == 0) return &g_known_modules[i];
  }
  return NULL;
}

static const struct module_entry* module_from_handle(uint32_t handle) {
  if (handle == EXE_HANDLE) return &g_known_modules[sizeof(g_known_modules) /
                                                    sizeof(g_known_modules[0]) - 1];
  for (size_t i = 0; i < sizeof(g_known_modules) / sizeof(g_known_modules[0]); ++i) {
    if (g_known_modules[i].handle == handle) return &g_known_modules[i];
  }
  return NULL;
}

void k32_GetModuleFileNameA(void) {
  uint32_t module = ARG(0);
  uint32_t buffer = ARG(1);
  uint32_t size = ARG(2);
  char path[K32_MAX_PATH + 64];
  if (module == 0 || module == EXE_HANDLE) {
    snprintf(path, sizeof(path), "C:\\SecretAgent\\SecretAgent.exe");
  } else {
    const struct module_entry* entry = module_from_handle(module);
    if (entry == NULL) {
      k32_set_last_error(ERROR_MOD_NOT_FOUND);
      g_eax = 0;
      return;
    }
    snprintf(path, sizeof(path), "C:\\SecretAgent\\%s", entry->name);
  }
  uint32_t len = (uint32_t)strlen(path);
  if (size == 0) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  if (buffer == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (len >= size) {
    k32_copy_to_guest(buffer, path, size);
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = size;
    return;
  }
  k32_copy_to_guest(buffer, path, size);
  g_eax = len;
}

void k32_LoadLibraryA(void) {
  uint32_t name_va = ARG(0);
  if (name_va == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  const struct module_entry* entry = find_module((const char*)SAB_G2H(name_va));
  if (entry == NULL) {
    k32_set_last_error(ERROR_MOD_NOT_FOUND);
    g_eax = 0;
    return;
  }
  g_eax = entry->handle;
}

void k32_FreeLibrary(void) {
  const struct module_entry* entry = module_from_handle(ARG(0));
  if (entry == NULL) {
    k32_set_last_error(ERROR_MOD_NOT_FOUND);
    g_eax = 0;
    return;
  }
  g_eax = 1;
}

void k32_GetModuleHandleA(void) {
  uint32_t name_va = ARG(0);
  if (name_va == 0) {
    g_eax = EXE_HANDLE;
    return;
  }
  const struct module_entry* entry = find_module((const char*)SAB_G2H(name_va));
  if (entry == NULL) {
    k32_set_last_error(ERROR_MOD_NOT_FOUND);
    g_eax = 0;
    return;
  }
  g_eax = entry->handle;
}

void k32_GetProcAddress(void) {
  uint32_t module = ARG(0);
  uint32_t name_va = ARG(1);
  const struct module_entry* entry = module_from_handle(module);
  if (entry == NULL) {
    k32_set_last_error(ERROR_MOD_NOT_FOUND);
    g_eax = 0;
    return;
  }
  const char* name = NULL;
  uint16_t ordinal = 0;
  if (name_va < 0x10000u) {
    ordinal = (uint16_t)name_va;
  } else if (name_va != 0) {
    name = (const char*)SAB_G2H(name_va);
  } else {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t va = sab_lookup_export(entry->name, name, ordinal);
  if (va == 0) {
    k32_set_last_error(ERROR_PROC_NOT_FOUND);
    g_eax = 0;
    return;
  }
  g_eax = va;
}

/* ── System information ────────────────────────────────────────────────── */
void k32_GetSystemInfo(void) {
  uint32_t out = ARG(0);
  if (out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  memset(SAB_G2H(out), 0, 36);
  sab_wr16(out + 0, 0); /* PROCESSOR_ARCHITECTURE_INTEL */
  sab_wr16(out + 2, 0);
  sab_wr32(out + 4, 4096);          /* page size */
  sab_wr32(out + 8, 0x00010000u);   /* minimum application address */
  sab_wr32(out + 12, 0x7FFEFFFFu);  /* maximum application address */
  sab_wr32(out + 16, 1);            /* active processor mask */
  sab_wr32(out + 20, 1);            /* processors */
  sab_wr32(out + 24, 586);          /* PROCESSOR_INTEL_PENTIUM */
  sab_wr32(out + 28, 0x10000);      /* allocation granularity */
  sab_wr16(out + 32, 6);            /* processor level */
  sab_wr16(out + 34, 0x0A00);       /* revision */
}

void k32_GlobalMemoryStatus(void) {
  uint32_t out = ARG(0);
  if (out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  const uint32_t total_phys = 256u * 1024u * 1024u;
  const uint32_t avail_phys = 192u * 1024u * 1024u;
  const uint32_t total_page = 512u * 1024u * 1024u;
  memset(SAB_G2H(out), 0, 32);
  sab_wr32(out + 0, 32);                          /* dwLength */
  sab_wr32(out + 4, 25);                          /* dwMemoryLoad */
  sab_wr32(out + 8, total_phys);
  sab_wr32(out + 12, avail_phys);
  sab_wr32(out + 16, total_page);
  sab_wr32(out + 20, total_page);
  sab_wr32(out + 24, 0x7FFFFFFFu);                /* total virtual */
  sab_wr32(out + 28, 0x5FFFFFFFu);                /* available virtual */
}

/* ── Timing ───────────────────────────────────────────────────────────── */
void k32_QueryPerformanceFrequency(void) {
  uint32_t out = ARG(0);
  if (out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  sab_wr32(out, 10000000u);
  sab_wr32(out + 4, 0);
  g_eax = 1;
}

void k32_QueryPerformanceCounter(void) {
  uint32_t out = ARG(0);
  if (out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint64_t now = k32_now_ns() / 100ull;
  sab_wr32(out, (uint32_t)now);
  sab_wr32(out + 4, (uint32_t)(now >> 32));
  g_eax = 1;
}

void k32_Sleep(void) {
  uint32_t ms = ARG(0);
  if (ms == 0) {
    sched_yield();
    return;
  }
  struct timespec ts;
  ts.tv_sec = ms / 1000u;
  ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
  while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
  }
}

/* ── Date and time ────────────────────────────────────────────────────── */
static void write_systemtime(uint32_t out, const struct tm* tm, long nsec) {
  memset(SAB_G2H(out), 0, 16);
  sab_wr16(out + 0, (uint16_t)(tm->tm_year + 1900));
  sab_wr16(out + 2, (uint16_t)(tm->tm_mon + 1));
  sab_wr16(out + 4, (uint16_t)tm->tm_wday);
  sab_wr16(out + 6, (uint16_t)tm->tm_mday);
  sab_wr16(out + 8, (uint16_t)tm->tm_hour);
  sab_wr16(out + 10, (uint16_t)tm->tm_min);
  sab_wr16(out + 12, (uint16_t)tm->tm_sec);
  sab_wr16(out + 14, (uint16_t)(nsec / 1000000L));
}

void k32_GetSystemTime(void) {
  uint32_t out = ARG(0);
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  struct tm tm;
  gmtime_r(&ts.tv_sec, &tm);
  write_systemtime(out, &tm, ts.tv_nsec);
}

void k32_GetLocalTime(void) {
  uint32_t out = ARG(0);
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  struct tm tm;
  localtime_r(&ts.tv_sec, &tm);
  write_systemtime(out, &tm, ts.tv_nsec);
}

static void write_wide_ascii(uint32_t va, const char* s, size_t chars) {
  for (size_t i = 0; i < chars; ++i) {
    sab_wr16(va + (uint32_t)(i * 2), (uint16_t)(i < strlen(s) ? (uint8_t)s[i] : 0));
  }
}

void k32_GetTimeZoneInformation(void) {
  uint32_t out = ARG(0);
  if (out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = (uint32_t)-1;
    return;
  }
  memset(SAB_G2H(out), 0, 172);
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  struct tm tm;
  localtime_r(&ts.tv_sec, &tm);
  long offset = tm.tm_gmtoff; /* seconds east of UTC */
  sab_wr32(out + 0, (uint32_t)(uint32_t)(-(int32_t)(offset / 60)));
  write_wide_ascii(out + 4, "Standard Time", 32);
  sab_wr32(out + 84, 0); /* StandardBias */
  write_wide_ascii(out + 88, "Daylight Time", 32);
  sab_wr32(out + 168, 0); /* DaylightBias */
  g_eax = tm.tm_isdst > 0 ? TIME_ZONE_ID_DAYLIGHT : TIME_ZONE_ID_STANDARD;
}

/* ── Process/thread ───────────────────────────────────────────────────── */
void k32_GetCurrentProcess(void) { g_eax = K32_INVALID_HANDLE_VALUE; }

void k32_GetCurrentThreadId(void) { g_eax = 1; }

void k32_ExitProcess(void) {
  uint32_t code = ARG(0);
  fflush(NULL);
  exit((int)code);
}

void k32_TerminateProcess(void) {
  uint32_t code = ARG(1);
  fflush(NULL);
  exit((int)code);
}

/* ── Critical sections ────────────────────────────────────────────────── */
#define CS_LOCKCOUNT 4u
#define CS_RECURSION 8u
#define CS_OWNER 12u

static void critical_enter(uint32_t cs) {
  uint32_t tid = 1;
  int32_t lock = (int32_t)sab_rd32(cs + CS_LOCKCOUNT);
  uint32_t owner = sab_rd32(cs + CS_OWNER);
  if (lock == -1 || owner == 0) {
    sab_wr32(cs + CS_LOCKCOUNT, 0);
    sab_wr32(cs + CS_RECURSION, 1);
    sab_wr32(cs + CS_OWNER, tid);
  } else if (owner == tid) {
    sab_wr32(cs + CS_LOCKCOUNT, (uint32_t)(lock + 1));
    sab_wr32(cs + CS_RECURSION, sab_rd32(cs + CS_RECURSION) + 1);
  } else {
    /* Single-threaded game: treat contention as ownership (never blocks). */
    sab_wr32(cs + CS_LOCKCOUNT, (uint32_t)(lock + 1));
    sab_wr32(cs + CS_RECURSION, sab_rd32(cs + CS_RECURSION) + 1);
    sab_wr32(cs + CS_OWNER, tid);
  }
}

static void critical_leave(uint32_t cs) {
  uint32_t recursion = sab_rd32(cs + CS_RECURSION);
  if (recursion > 1) {
    sab_wr32(cs + CS_RECURSION, recursion - 1);
    sab_wr32(cs + CS_LOCKCOUNT, sab_rd32(cs + CS_LOCKCOUNT) - 1);
  } else {
    sab_wr32(cs + CS_RECURSION, 0);
    sab_wr32(cs + CS_LOCKCOUNT, 0xFFFFFFFFu);
    sab_wr32(cs + CS_OWNER, 0);
  }
}

void k32_InitializeCriticalSection(void) {
  uint32_t cs = ARG(0);
  if (cs == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  memset(SAB_G2H(cs), 0, 24);
  sab_wr32(cs + CS_LOCKCOUNT, 0xFFFFFFFFu);
}

void k32_EnterCriticalSection(void) {
  uint32_t cs = ARG(0);
  if (cs == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  critical_enter(cs);
}

void k32_LeaveCriticalSection(void) {
  uint32_t cs = ARG(0);
  if (cs == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  critical_leave(cs);
}

void k32_DeleteCriticalSection(void) {
  uint32_t cs = ARG(0);
  if (cs == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  memset(SAB_G2H(cs), 0, 24);
}

/* ── TLS ──────────────────────────────────────────────────────────────── */
#define TLS_SLOTS 64
#define TLS_FREE 0xFFFFFFFFu

static uint32_t g_tls_array;
static bool g_tls_initialised;

static bool tls_init(void) {
  if (g_tls_initialised) return g_tls_array != 0;
  g_tls_initialised = true;
  g_tls_array = sab_guest_alloc(TLS_SLOTS * 4u, 4);
  if (g_tls_array == 0) return false;
  for (uint32_t i = 0; i < TLS_SLOTS; ++i) sab_wr32(g_tls_array + i * 4u, TLS_FREE);
  sab_wr32(g_fs_base + 0x2Cu, g_tls_array);
  return true;
}

void k32_TlsAlloc(void) {
  if (!tls_init()) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = TLS_FREE;
    return;
  }
  for (uint32_t i = 0; i < TLS_SLOTS; ++i) {
    if (sab_rd32(g_tls_array + i * 4u) == TLS_FREE) {
      sab_wr32(g_tls_array + i * 4u, 0);
      g_eax = i;
      return;
    }
  }
  k32_set_last_error(ERROR_NO_MORE_ITEMS);
  g_eax = TLS_FREE;
}

void k32_TlsGetValue(void) {
  uint32_t index = ARG(0);
  if (!tls_init() || index >= TLS_SLOTS) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  g_eax = sab_rd32(g_tls_array + index * 4u);
}

void k32_TlsSetValue(void) {
  uint32_t index = ARG(0);
  uint32_t value = ARG(1);
  if (!tls_init() || index >= TLS_SLOTS) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  sab_wr32(g_tls_array + index * 4u, value);
  g_eax = 1;
}

/* ── Interlocked ──────────────────────────────────────────────────────── */
void k32_InterlockedIncrement(void) {
  uint32_t va = ARG(0);
  if (va < 0x10000u) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t* p = (uint32_t*)SAB_G2H(va);
  g_eax = __atomic_add_fetch(p, 1u, __ATOMIC_SEQ_CST);
}

void k32_InterlockedDecrement(void) {
  uint32_t va = ARG(0);
  if (va < 0x10000u) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t* p = (uint32_t*)SAB_G2H(va);
  g_eax = __atomic_sub_fetch(p, 1u, __ATOMIC_SEQ_CST);
}

void k32_InterlockedExchange(void) {
  uint32_t va = ARG(0);
  uint32_t value = ARG(1);
  if (va < 0x10000u) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t* p = (uint32_t*)SAB_G2H(va);
  g_eax = __atomic_exchange_n(p, value, __ATOMIC_SEQ_CST);
}

/* ── Structured exception handling ────────────────────────────────────── */
void k32_SetUnhandledExceptionFilter(void) {
  uint32_t filter = ARG(0);
  uint32_t old = g_unhandled_exception_filter;
  g_unhandled_exception_filter = filter;
  g_eax = old;
}

void k32_UnhandledExceptionFilter(void) {
  uint32_t info = ARG(0);
  uint32_t filter = g_unhandled_exception_filter;
  if (filter != 0) {
    uint32_t arg = info;
    g_eax = sab_call_guest(filter, 1, &arg);
  } else {
    g_eax = EXCEPTION_EXECUTE_HANDLER;
  }
}

static uint32_t exception_record(uint32_t code, uint32_t flags, uint32_t nargs,
                                 uint32_t args_va) {
  uint32_t rec = sab_guest_alloc(80, 4);
  if (rec == 0) sab_fatal("kernel32: cannot allocate EXCEPTION_RECORD");
  memset(SAB_G2H(rec), 0, 80);
  sab_wr32(rec + 0, code);
  sab_wr32(rec + 4, flags);
  sab_wr32(rec + 8, 0);
  sab_wr32(rec + 12, sab_rd32(g_esp + 16)); /* caller's return address */
  uint32_t count = nargs < 15 ? nargs : 15;
  sab_wr32(rec + 16, count);
  for (uint32_t i = 0; i < count; ++i) {
    sab_wr32(rec + 20 + i * 4u, args_va ? sab_rd32(args_va + i * 4u) : 0);
  }
  return rec;
}

void k32_RaiseException(void) {
  uint32_t code = ARG(0);
  uint32_t flags = ARG(1);
  uint32_t nargs = ARG(2);
  uint32_t args_va = ARG(3);
  uint32_t rec = exception_record(code, flags, nargs, args_va);
  sab_seh_raise(rec);
  sab_guest_free(rec);
  g_eax = 0;
}

void k32_RtlUnwind(void) {
  uint32_t target_frame = ARG(0);
  uint32_t target_ip = ARG(1);
  uint32_t record = ARG(2);
  uint32_t retval = ARG(3);
  (void)target_ip;
  (void)retval;
  if (record == 0) {
    record = exception_record(STATUS_UNWIND, EXCEPTION_UNWINDING, 0, 0);
    sab_seh_unwind(target_frame, record);
    sab_guest_free(record);
  } else {
    sab_seh_unwind(target_frame, record);
  }
  g_eax = 0;
}

/* ── Diagnostics and message formatting ───────────────────────────────── */
void k32_OutputDebugStringA(void) {
  uint32_t va = ARG(0);
  if (va == 0) {
    sab_log("OutputDebugStringA: (null)");
    return;
  }
  sab_log("OutputDebugStringA: %s", (const char*)SAB_G2H(va));
}

static const char* system_message(uint32_t id) {
  switch (id) {
    case 0: return "The operation completed successfully.";
    case ERROR_FILE_NOT_FOUND: return "The system cannot find the file specified.";
    case ERROR_PATH_NOT_FOUND: return "The system cannot find the path specified.";
    case ERROR_ACCESS_DENIED: return "Access is denied.";
    case ERROR_INVALID_HANDLE: return "The handle is invalid.";
    case ERROR_NOT_ENOUGH_MEMORY: return "Not enough storage is available to process this command.";
    case ERROR_INVALID_PARAMETER: return "The parameter is incorrect.";
    case ERROR_INSUFFICIENT_BUFFER: return "The data area passed to a system call is too small.";
    case ERROR_PROC_NOT_FOUND: return "The specified procedure could not be found.";
    case ERROR_MOD_NOT_FOUND: return "The specified module could not be found.";
    case ERROR_ALREADY_EXISTS: return "Cannot create a file when that file already exists.";
    case ERROR_MORE_DATA: return "More data is available.";
    default: return NULL;
  }
}

/* Formats %1..%9 insertions from a va_list-like guest pointer. */
static size_t format_inserts(const char* src, uint32_t args_va, bool argument_array,
                             char* out, size_t cap) {
  size_t o = 0;
  const char* p = src;
  while (*p && o + 1 < cap) {
    if (*p != '%') {
      out[o++] = *p++;
      continue;
    }
    if (p[1] == '%') {
      out[o++] = '%';
      p += 2;
      continue;
    }
    if (p[1] >= '1' && p[1] <= '9') {
      uint32_t index = (uint32_t)(p[1] - '1');
      p += 2;
      bool as_string = false;
      if (*p == '!') {
        const char* end = strchr(p + 1, '!');
        if (end != NULL) {
          if ((end - p) >= 2 && (p[1] == 's' || p[1] == 'S')) as_string = true;
          p = end + 1;
        }
      }
      uint32_t arg;
      if (args_va == 0) {
        arg = 0;
      } else if (argument_array) {
        arg = sab_rd32(args_va + index * 4u);
      } else {
        uint32_t list = sab_rd32(args_va);
        arg = list ? sab_rd32(list + index * 4u) : 0;
      }
      if (as_string) {
        const char* s = arg ? (const char*)SAB_G2H(arg) : "(null)";
        while (*s && o + 1 < cap) out[o++] = *s++;
      } else {
        char num[32];
        int n = snprintf(num, sizeof(num), "%u", arg);
        if (n > 0) {
          for (int i = 0; i < n && o + 1 < cap; ++i) out[o++] = num[i];
        }
      }
      continue;
    }
    out[o++] = *p++;
  }
  out[o] = '\0';
  return o;
}

void k32_FormatMessageA(void) {
  uint32_t flags = ARG(0);
  uint32_t source = ARG(1);
  uint32_t message_id = ARG(2);
  uint32_t buffer = ARG(4);
  uint32_t size = ARG(5);
  uint32_t args_va = ARG(6);

  char src[4096];
  src[0] = '\0';
  bool from_system = false;
  if (flags & FORMAT_MESSAGE_FROM_STRING) {
    if (source == 0) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = 0;
      return;
    }
    snprintf(src, sizeof(src), "%s", (const char*)SAB_G2H(source));
  } else if (flags & FORMAT_MESSAGE_FROM_SYSTEM) {
    const char* msg = system_message(message_id);
    if (msg == NULL) {
      k32_set_last_error(ERROR_MR_MID_NOT_FOUND);
      g_eax = 0;
      return;
    }
    snprintf(src, sizeof(src), "%s", msg);
    from_system = true;
  } else {
    if (flags & FORMAT_MESSAGE_FROM_HMODULE) {
      sab_unimplemented("FormatMessageA(FORMAT_MESSAGE_FROM_HMODULE)");
    }
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }

  char out[4200];
  size_t len;
  if ((flags & FORMAT_MESSAGE_IGNORE_INSERTS) || args_va == 0) {
    snprintf(out, sizeof(out), "%s", src);
    len = strlen(out);
  } else {
    len = format_inserts(src, args_va,
                         (flags & FORMAT_MESSAGE_ARGUMENT_ARRAY) != 0, out, sizeof(out));
  }
  if (from_system && len + 2 < sizeof(out)) {
    out[len++] = '\r';
    out[len++] = '\n';
    out[len] = '\0';
  }

  if (flags & FORMAT_MESSAGE_ALLOCATE_BUFFER) {
    if (buffer == 0) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = 0;
      return;
    }
    uint32_t mem = sab_guest_alloc((uint32_t)len + 1, 1);
    if (mem == 0) {
      k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
      g_eax = 0;
      return;
    }
    memcpy(SAB_G2H(mem), out, len + 1);
    sab_wr32(buffer, mem);
    g_eax = (uint32_t)len;
    return;
  }
  if (buffer == 0 || size == 0 || len >= size) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = 0;
    return;
  }
  memcpy(SAB_G2H(buffer), out, len + 1);
  g_eax = (uint32_t)len;
}

/* ── Export table ─────────────────────────────────────────────────────── */
static const struct sab_export k32_exports[] = {
    {"KERNEL32.DLL", "QueryPerformanceFrequency", 0, k32_QueryPerformanceFrequency, 4},
    {"KERNEL32.DLL", "GetLastError", 0, k32_GetLastError, 0},
    {"KERNEL32.DLL", "SetLastError", 0, k32_SetLastError, 4},
    {"KERNEL32.DLL", "GetModuleFileNameA", 0, k32_GetModuleFileNameA, 12},
    {"KERNEL32.DLL", "QueryPerformanceCounter", 0, k32_QueryPerformanceCounter, 4},
    {"KERNEL32.DLL", "FreeLibrary", 0, k32_FreeLibrary, 4},
    {"KERNEL32.DLL", "GetLogicalDrives", 0, k32_GetLogicalDrives, 0},
    {"KERNEL32.DLL", "GetVolumeInformationA", 0, k32_GetVolumeInformationA, 32},
    {"KERNEL32.DLL", "GetDriveTypeA", 0, k32_GetDriveTypeA, 4},
    {"KERNEL32.DLL", "GlobalMemoryStatus", 0, k32_GlobalMemoryStatus, 4},
    {"KERNEL32.DLL", "GetSystemInfo", 0, k32_GetSystemInfo, 4},
    {"KERNEL32.DLL", "GetProcAddress", 0, k32_GetProcAddress, 8},
    {"KERNEL32.DLL", "LoadLibraryA", 0, k32_LoadLibraryA, 4},
    {"KERNEL32.DLL", "MultiByteToWideChar", 0, k32_MultiByteToWideChar, 24},
    {"KERNEL32.DLL", "OutputDebugStringA", 0, k32_OutputDebugStringA, 4},
    {"KERNEL32.DLL", "FormatMessageA", 0, k32_FormatMessageA, 28},
    {"KERNEL32.DLL", "CloseHandle", 0, k32_CloseHandle, 4},
    {"KERNEL32.DLL", "CreateFileA", 0, k32_CreateFileA, 28},
    {"KERNEL32.DLL", "FileTimeToDosDateTime", 0, k32_FileTimeToDosDateTime, 12},
    {"KERNEL32.DLL", "GetFileInformationByHandle", 0, k32_GetFileInformationByHandle, 8},
    {"KERNEL32.DLL", "SetFilePointer", 0, k32_SetFilePointer, 16},
    {"KERNEL32.DLL", "GetFileSize", 0, k32_GetFileSize, 8},
    {"KERNEL32.DLL", "ReadFile", 0, k32_ReadFile, 20},
    {"KERNEL32.DLL", "GetCurrentDirectoryA", 0, k32_GetCurrentDirectoryA, 8},
    {"KERNEL32.DLL", "WriteFile", 0, k32_WriteFile, 20},
    {"KERNEL32.DLL", "FindClose", 0, k32_FindClose, 4},
    {"KERNEL32.DLL", "FindFirstFileA", 0, k32_FindFirstFileA, 8},
    {"KERNEL32.DLL", "CreateDirectoryA", 0, k32_CreateDirectoryA, 8},
    {"KERNEL32.DLL", "CreateFileMappingA", 0, k32_CreateFileMappingA, 24},
    {"KERNEL32.DLL", "MapViewOfFile", 0, k32_MapViewOfFile, 20},
    {"KERNEL32.DLL", "UnmapViewOfFile", 0, k32_UnmapViewOfFile, 4},
    {"KERNEL32.DLL", "WideCharToMultiByte", 0, k32_WideCharToMultiByte, 32},
    {"KERNEL32.DLL", "GetACP", 0, k32_GetACP, 0},
    {"KERNEL32.DLL", "EnterCriticalSection", 0, k32_EnterCriticalSection, 4},
    {"KERNEL32.DLL", "Sleep", 0, k32_Sleep, 4},
    {"KERNEL32.DLL", "InitializeCriticalSection", 0, k32_InitializeCriticalSection, 4},
    {"KERNEL32.DLL", "DeleteCriticalSection", 0, k32_DeleteCriticalSection, 4},
    {"KERNEL32.DLL", "LeaveCriticalSection", 0, k32_LeaveCriticalSection, 4},
    {"KERNEL32.DLL", "IsBadReadPtr", 0, k32_IsBadReadPtr, 8},
    {"KERNEL32.DLL", "RtlUnwind", 0, k32_RtlUnwind, 16},
    {"KERNEL32.DLL", "GetTimeZoneInformation", 0, k32_GetTimeZoneInformation, 4},
    {"KERNEL32.DLL", "GetSystemTime", 0, k32_GetSystemTime, 4},
    {"KERNEL32.DLL", "GetLocalTime", 0, k32_GetLocalTime, 4},
    {"KERNEL32.DLL", "RaiseException", 0, k32_RaiseException, 16},
    {"KERNEL32.DLL", "ExitProcess", 0, k32_ExitProcess, 4},
    {"KERNEL32.DLL", "TerminateProcess", 0, k32_TerminateProcess, 8},
    {"KERNEL32.DLL", "GetCurrentProcess", 0, k32_GetCurrentProcess, 0},
    {"KERNEL32.DLL", "GetModuleHandleA", 0, k32_GetModuleHandleA, 4},
    {"KERNEL32.DLL", "GetStartupInfoA", 0, k32_GetStartupInfoA, 4},
    {"KERNEL32.DLL", "GetCommandLineA", 0, k32_GetCommandLineA, 0},
    {"KERNEL32.DLL", "GetVersion", 0, k32_GetVersion, 0},
    {"KERNEL32.DLL", "HeapFree", 0, k32_HeapFree, 12},
    {"KERNEL32.DLL", "HeapAlloc", 0, k32_HeapAlloc, 12},
    {"KERNEL32.DLL", "GetFileAttributesA", 0, k32_GetFileAttributesA, 4},
    {"KERNEL32.DLL", "HeapReAlloc", 0, k32_HeapReAlloc, 16},
    {"KERNEL32.DLL", "SetCurrentDirectoryA", 0, k32_SetCurrentDirectoryA, 4},
    {"KERNEL32.DLL", "GetCurrentThreadId", 0, k32_GetCurrentThreadId, 0},
    {"KERNEL32.DLL", "TlsSetValue", 0, k32_TlsSetValue, 8},
    {"KERNEL32.DLL", "TlsAlloc", 0, k32_TlsAlloc, 0},
    {"KERNEL32.DLL", "TlsGetValue", 0, k32_TlsGetValue, 4},
    {"KERNEL32.DLL", "HeapSize", 0, k32_HeapSize, 12},
    {"KERNEL32.DLL", "SetUnhandledExceptionFilter", 0, k32_SetUnhandledExceptionFilter, 4},
    {"KERNEL32.DLL", "GetCPInfo", 0, k32_GetCPInfo, 8},
    {"KERNEL32.DLL", "GetOEMCP", 0, k32_GetOEMCP, 0},
    {"KERNEL32.DLL", "UnhandledExceptionFilter", 0, k32_UnhandledExceptionFilter, 4},
    {"KERNEL32.DLL", "FreeEnvironmentStringsA", 0, k32_FreeEnvironmentStringsA, 4},
    {"KERNEL32.DLL", "FreeEnvironmentStringsW", 0, k32_FreeEnvironmentStringsW, 4},
    {"KERNEL32.DLL", "GetEnvironmentStrings", 0, k32_GetEnvironmentStrings, 0},
    {"KERNEL32.DLL", "GetEnvironmentStringsW", 0, k32_GetEnvironmentStringsW, 0},
    {"KERNEL32.DLL", "SetHandleCount", 0, k32_SetHandleCount, 4},
    {"KERNEL32.DLL", "GetStdHandle", 0, k32_GetStdHandle, 4},
    {"KERNEL32.DLL", "GetFileType", 0, k32_GetFileType, 4},
    {"KERNEL32.DLL", "GetEnvironmentVariableA", 0, k32_GetEnvironmentVariableA, 12},
    {"KERNEL32.DLL", "GetVersionExA", 0, k32_GetVersionExA, 4},
    {"KERNEL32.DLL", "HeapDestroy", 0, k32_HeapDestroy, 4},
    {"KERNEL32.DLL", "HeapCreate", 0, k32_HeapCreate, 12},
    {"KERNEL32.DLL", "VirtualFree", 0, k32_VirtualFree, 12},
    {"KERNEL32.DLL", "VirtualAlloc", 0, k32_VirtualAlloc, 16},
    {"KERNEL32.DLL", "IsBadWritePtr", 0, k32_IsBadWritePtr, 8},
    {"KERNEL32.DLL", "InterlockedDecrement", 0, k32_InterlockedDecrement, 4},
    {"KERNEL32.DLL", "InterlockedIncrement", 0, k32_InterlockedIncrement, 4},
    {"KERNEL32.DLL", "IsBadCodePtr", 0, k32_IsBadCodePtr, 4},
    {"KERNEL32.DLL", "GetStringTypeA", 0, k32_GetStringTypeA, 20},
    {"KERNEL32.DLL", "GetStringTypeW", 0, k32_GetStringTypeW, 16},
    {"KERNEL32.DLL", "LCMapStringA", 0, k32_LCMapStringA, 24},
    {"KERNEL32.DLL", "LCMapStringW", 0, k32_LCMapStringW, 24},
    {"KERNEL32.DLL", "SetStdHandle", 0, k32_SetStdHandle, 8},
    {"KERNEL32.DLL", "FlushFileBuffers", 0, k32_FlushFileBuffers, 4},
    {"KERNEL32.DLL", "SetEndOfFile", 0, k32_SetEndOfFile, 4},
    {"KERNEL32.DLL", "CompareStringA", 0, k32_CompareStringA, 24},
    {"KERNEL32.DLL", "CompareStringW", 0, k32_CompareStringW, 24},
    {"KERNEL32.DLL", "SetEnvironmentVariableA", 0, k32_SetEnvironmentVariableA, 8},
    {"KERNEL32.DLL", "InterlockedExchange", 0, k32_InterlockedExchange, 8},

    {"ADVAPI32.DLL", "RegCloseKey", 0, k32_RegCloseKey, 4},
    {"ADVAPI32.DLL", "RegQueryValueExA", 0, k32_RegQueryValueExA, 24},
    {"ADVAPI32.DLL", "RegOpenKeyExA", 0, k32_RegOpenKeyExA, 20},

    {"WINMM.DLL", "timeGetTime", 0, k32_timeGetTime, 0},

    {"OLE32.DLL", "CoCreateInstance", 0, k32_CoCreateInstance, 20},
    {"OLE32.DLL", "CoUninitialize", 0, k32_CoUninitialize, 0},
    {"OLE32.DLL", "CoInitialize", 0, k32_CoInitialize, 4},
};

static bool g_kernel32_registered;

void sab_register_kernel32(void) {
  if (g_kernel32_registered) return;
  g_kernel32_registered = true;
  k32_path_init();
  sab_register_exports(k32_exports, sizeof(k32_exports) / sizeof(k32_exports[0]));
}
