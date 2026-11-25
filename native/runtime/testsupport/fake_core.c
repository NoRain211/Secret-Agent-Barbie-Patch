/* Minimal stand-in for runtime/core, for module unit tests only.
 *
 * Provides guest memory (a lazily backed 4 GiB mapping), a bump allocator,
 * host-function and export registries, sab_icall/sab_call_guest for host
 * functions, sab_com_new and logging. It does not load the game or run
 * recompiled code. Tests call sab_test_init() first.
 */
#include "sab/testsupport.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/mman.h>

uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp;
uint32_t g_seh_ebp;
uint32_t g_fs_base;
uint32_t g_unhandled_exception_filter;
uint8_t* g_mem;

const struct sab_func_entry sab_recomp_funcs[1];
const size_t sab_recomp_func_count = 0;
const uint32_t sab_recomp_entry_va = 0;

#define HOST_FN_BASE 0xFE000000u
#define HOST_FN_STRIDE 16u
#define MAX_HOST_FNS 8192
#define MAX_EXPORTS 1024

struct host_fn {
  const char* name;
  sab_fn fn;
  uint32_t arg_bytes;
};

static struct host_fn host_fns[MAX_HOST_FNS];
static size_t host_fn_count;
static struct sab_export exports[MAX_EXPORTS];
static uint32_t export_vas[MAX_EXPORTS];
static size_t export_count;
static uint32_t heap_next = 0x02000000u;

void sab_test_init(void) {
  if (g_mem == NULL) {
    void* mem = mmap(NULL, 1ull << 32, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (mem == MAP_FAILED) {
      perror("fake core: mmap 4 GiB");
      abort();
    }
    g_mem = mem;
  }
  g_esp = 0x017FFFF0u;
  g_fs_base = 0x00010000u;
  sab_wr32(g_fs_base + 0x00, 0xFFFFFFFFu); /* empty SEH chain */
  sab_wr32(g_fs_base + 0x18, g_fs_base);
}

uint32_t sab_guest_alloc(uint32_t size, uint32_t align) {
  if (align < 16) align = 16;
  uint32_t va = (heap_next + align - 1) & ~(align - 1);
  if ((uint64_t)va + size > 0x40000000u) return 0;
  heap_next = va + (size ? size : 1);
  memset(g_mem + va, 0, size);
  return va;
}

void sab_guest_free(uint32_t va) { (void)va; }

uint32_t sab_guest_strdup(const char* s) {
  uint32_t len = (uint32_t)strlen(s) + 1;
  uint32_t va = sab_guest_alloc(len, 1);
  if (va) memcpy(g_mem + va, s, len);
  return va;
}

uint32_t sab_register_host_fn(const char* debug_name, sab_fn fn, uint32_t arg_bytes) {
  if (host_fn_count == MAX_HOST_FNS) sab_fatal("fake core: too many host functions");
  host_fns[host_fn_count] = (struct host_fn){debug_name, fn, arg_bytes};
  return HOST_FN_BASE + HOST_FN_STRIDE * (uint32_t)host_fn_count++;
}

void sab_icall(uint32_t va) {
  uint32_t index = (va - HOST_FN_BASE) / HOST_FN_STRIDE;
  if (va < HOST_FN_BASE || index >= host_fn_count) {
    sab_fatal("fake core: call to unknown VA 0x%08x", va);
  }
  struct host_fn* f = &host_fns[index];
  sab_pop(); /* return address */
  f->fn();
  g_esp += f->arg_bytes;
}

uint32_t sab_call_guest(uint32_t va, int nargs, const uint32_t* args) {
  uint32_t saved_esp = g_esp, ebx = g_ebx, esi = g_esi, edi = g_edi;
  for (int i = nargs - 1; i >= 0; --i) sab_push(args[i]);
  sab_push(0xDEADC0DEu); /* sentinel return address */
  sab_icall(va);
  g_esp = saved_esp;
  g_ebx = ebx;
  g_esi = esi;
  g_edi = edi;
  return g_eax;
}

void sab_register_exports(const struct sab_export* list, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (export_count == MAX_EXPORTS) sab_fatal("fake core: too many exports");
    exports[export_count++] = list[i];
  }
}

uint32_t sab_lookup_export(const char* dll, const char* name, uint16_t ordinal) {
  for (size_t i = 0; i < export_count; ++i) {
    const struct sab_export* e = &exports[i];
    if (strcasecmp(e->dll, dll) != 0) continue;
    bool match = name ? (e->name && strcmp(e->name, name) == 0)
                      : (ordinal != 0 && e->ordinal == ordinal);
    if (!match) continue;
    if (!export_vas[i]) export_vas[i] = sab_register_host_fn(e->name, e->fn, e->arg_bytes);
    return export_vas[i];
  }
  return 0;
}

uint32_t sab_com_new(const struct sab_com_method* methods, size_t count, uint32_t extra_bytes) {
  uint32_t vtable = sab_guest_alloc((uint32_t)(4 * count), 4);
  for (size_t i = 0; i < count; ++i) {
    sab_wr32(vtable + 4 * (uint32_t)i,
             sab_register_host_fn(methods[i].name, methods[i].fn, methods[i].arg_bytes));
  }
  uint32_t object = sab_guest_alloc(4 + extra_bytes, 8);
  sab_wr32(object, vtable);
  return object;
}

uint32_t sab_test_call(uint32_t va, int nargs, ...) {
  uint32_t args[16];
  va_list ap;
  va_start(ap, nargs);
  for (int i = 0; i < nargs && i < 16; ++i) args[i] = va_arg(ap, uint32_t);
  va_end(ap);
  return sab_call_guest(va, nargs, args);
}

uint32_t sab_test_com_call(uint32_t object, uint32_t method_index, int nargs, ...) {
  uint32_t args[17];
  args[0] = object;
  va_list ap;
  va_start(ap, nargs);
  for (int i = 0; i < nargs && i < 16; ++i) args[i + 1] = va_arg(ap, uint32_t);
  va_end(ap);
  uint32_t fn = sab_rd32(sab_rd32(object) + 4 * method_index);
  return sab_call_guest(fn, nargs + 1, args);
}

void sab_seh_raise(uint32_t record_va) { sab_fatal("fake core: exception raised (record 0x%08x)", record_va); }
void sab_seh_unwind(uint32_t target_frame_va, uint32_t record_va) {
  (void)record_va;
  sab_wr32(g_fs_base, target_frame_va);
}

void sab_log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}

void sab_unimplemented(const char* what) { sab_log("unimplemented: %s", what); }

void sab_fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}
