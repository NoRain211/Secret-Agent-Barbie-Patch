/* Synthetic host-function VAs, named export registry, and COM object
 * construction.  Guest VAs 0xFE000000 + 16*i are never dereferenced; the
 * dispatcher maps them back to `sab_fn` pointers. */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_HOST_FNS ((SAB_HOST_FN_LIMIT - SAB_HOST_FN_BASE) / SAB_HOST_FN_STRIDE)

struct host_record {
  char* name;
  sab_fn fn;
  uint32_t arg_bytes;
};

static pthread_mutex_t g_registry_lock = PTHREAD_MUTEX_INITIALIZER;
static struct host_record* g_host_fns;
static size_t g_host_count;
static size_t g_host_capacity;

struct export_record {
  char* dll;
  char* name;
  uint16_t ordinal;
  sab_fn fn;
  uint32_t arg_bytes;
  uint32_t va; /* cached synthetic VA, 0 until first lookup */
};

static struct export_record* g_exports;
static size_t g_export_count;
static size_t g_export_capacity;

static void null_bridge(void) { g_eax = 0; }

/* Win32 module names are case-insensitive and the .dll suffix is implied.
 * Accept KERNEL32, kernel32.dll and KERNEL32.DLL as the same module. */
static size_t dll_stem_length(const char* name) {
  size_t len = strlen(name);
  if (len >= 4 && strcasecmp(name + len - 4, ".dll") == 0) len -= 4;
  return len;
}

static bool dll_matches(const char* a, const char* b) {
  size_t alen = dll_stem_length(a);
  size_t blen = dll_stem_length(b);
  return alen == blen && strncasecmp(a, b, alen) == 0;
}

/* Caller holds g_registry_lock. */
static uint32_t register_host_fn_locked(const char* debug_name, sab_fn fn,
                                        uint32_t arg_bytes) {
  if (g_host_count >= MAX_HOST_FNS) return 0;
  if (g_host_count == g_host_capacity) {
    size_t cap = g_host_capacity ? g_host_capacity * 2 : 128;
    if (cap > MAX_HOST_FNS) cap = MAX_HOST_FNS;
    struct host_record* p = realloc(g_host_fns, cap * sizeof(*p));
    if (p == NULL) return 0;
    g_host_fns = p;
    g_host_capacity = cap;
  }
  uint32_t va = SAB_HOST_FN_BASE + (uint32_t)(SAB_HOST_FN_STRIDE * g_host_count);
  g_host_fns[g_host_count].name = sab_core_strdup(debug_name ? debug_name : "?");
  g_host_fns[g_host_count].fn = fn ? fn : null_bridge;
  g_host_fns[g_host_count].arg_bytes = arg_bytes;
  ++g_host_count;
  return va;
}

uint32_t sab_register_host_fn(const char* debug_name, sab_fn fn, uint32_t arg_bytes) {
  pthread_mutex_lock(&g_registry_lock);
  uint32_t va = register_host_fn_locked(debug_name, fn, arg_bytes);
  pthread_mutex_unlock(&g_registry_lock);
  return va;
}

uint32_t sab_core_host_fn_count(void) {
  pthread_mutex_lock(&g_registry_lock);
  uint32_t count = (uint32_t)g_host_count;
  pthread_mutex_unlock(&g_registry_lock);
  return count;
}

const char* sab_core_host_fn_name(uint32_t va) {
  if (va < SAB_HOST_FN_BASE || va >= SAB_HOST_FN_LIMIT) return NULL;
  uint32_t offset = va - SAB_HOST_FN_BASE;
  if (offset % SAB_HOST_FN_STRIDE != 0) return NULL;
  size_t index = offset / SAB_HOST_FN_STRIDE;
  pthread_mutex_lock(&g_registry_lock);
  const char* name = index < g_host_count ? g_host_fns[index].name : NULL;
  pthread_mutex_unlock(&g_registry_lock);
  return name;
}

sab_fn sab_core_host_fn_at(uint32_t va, uint32_t* arg_bytes) {
  if (va < SAB_HOST_FN_BASE || va >= SAB_HOST_FN_LIMIT) return NULL;
  uint32_t offset = va - SAB_HOST_FN_BASE;
  if (offset % SAB_HOST_FN_STRIDE != 0) return NULL;
  size_t index = offset / SAB_HOST_FN_STRIDE;
  pthread_mutex_lock(&g_registry_lock);
  sab_fn fn = index < g_host_count ? g_host_fns[index].fn : NULL;
  if (fn != NULL && arg_bytes != NULL) *arg_bytes = g_host_fns[index].arg_bytes;
  pthread_mutex_unlock(&g_registry_lock);
  return fn;
}

/* ── Exports ────────────────────────────────────────────────────────────── */

void sab_register_exports(const struct sab_export* exports, size_t count) {
  if (exports == NULL || count == 0) return;
  pthread_mutex_lock(&g_registry_lock);
  for (size_t i = 0; i < count; ++i) {
    const struct sab_export* e = &exports[i];
    if (e->dll == NULL) continue;
    if (g_export_count == g_export_capacity) {
      size_t cap = g_export_capacity ? g_export_capacity * 2 : 128;
      struct export_record* p = realloc(g_exports, cap * sizeof(*p));
      if (p == NULL) break;
      g_exports = p;
      g_export_capacity = cap;
    }
    struct export_record* r = &g_exports[g_export_count++];
    r->dll = sab_core_strdup(e->dll);
    r->name = e->name ? sab_core_strdup(e->name) : NULL;
    r->ordinal = e->ordinal;
    r->fn = e->fn;
    r->arg_bytes = e->arg_bytes;
    r->va = 0;
  }
  pthread_mutex_unlock(&g_registry_lock);
}

uint32_t sab_lookup_export(const char* dll, const char* name, uint16_t ordinal) {
  if (dll == NULL) return 0;
  pthread_mutex_lock(&g_registry_lock);
  struct export_record* found = NULL;
  for (size_t i = 0; i < g_export_count; ++i) {
    struct export_record* e = &g_exports[i];
    if (!dll_matches(e->dll, dll)) continue;
    if (name != NULL) {
      if (e->name != NULL && strcmp(e->name, name) == 0) {
        found = e;
        break;
      }
    } else if (ordinal != 0 && e->ordinal == ordinal) {
      found = e;
      break;
    }
  }
  uint32_t va = 0;
  if (found != NULL) {
    if (found->va == 0) {
      char debug[192];
      if (found->name != NULL) {
        snprintf(debug, sizeof(debug), "%s!%s", found->dll, found->name);
      } else {
        snprintf(debug, sizeof(debug), "%s!#%u", found->dll,
                 (unsigned)found->ordinal);
      }
      found->va = register_host_fn_locked(debug, found->fn, found->arg_bytes);
    }
    va = found->va;
  }
  pthread_mutex_unlock(&g_registry_lock);
  return va;
}

/* ── COM ────────────────────────────────────────────────────────────────── */

uint32_t sab_com_new(const struct sab_com_method* methods, size_t count,
                     uint32_t extra_bytes) {
  if (count > UINT32_MAX / 4u) return 0;
  if (count != 0 && methods == NULL) return 0;
  uint32_t vtable = sab_guest_alloc((uint32_t)(4 * count), 4);
  if (vtable == 0) return 0;
  for (size_t i = 0; i < count; ++i) {
    uint32_t fn_va = sab_register_host_fn(methods[i].name, methods[i].fn,
                                          methods[i].arg_bytes);
    if (fn_va == 0) {
      sab_guest_free(vtable);
      return 0;
    }
    sab_wr32(vtable + (uint32_t)(4 * i), fn_va);
  }
  uint64_t object_size = (uint64_t)4 + extra_bytes;
  if (object_size > UINT32_MAX) {
    sab_guest_free(vtable);
    return 0;
  }
  uint32_t object = sab_guest_alloc((uint32_t)object_size, 8);
  if (object == 0) {
    sab_guest_free(vtable);
    return 0;
  }
  sab_wr32(object, vtable);
  return object;
}
