/* Shared helpers for the kernel32 module unit tests. */
#ifndef SAB_KERNEL32_TEST_COMMON_H
#define SAB_KERNEL32_TEST_COMMON_H

#include <string.h>

#include "sab/testsupport.h"
#include "sab_kernel32.h"

static inline void test_init(void) {
  sab_test_init();
  sab_register_kernel32();
}

static inline uint32_t export_of(const char* dll, const char* name) {
  uint32_t va = sab_lookup_export(dll, name, 0);
  SAB_CHECK(va != 0);
  return va;
}

static inline uint32_t k32(const char* name) { return export_of("KERNEL32.DLL", name); }

static inline uint32_t advapi(const char* name) {
  return export_of("ADVAPI32.DLL", name);
}

static inline uint32_t ole32(const char* name) { return export_of("OLE32.DLL", name); }

static inline uint32_t winmm(const char* name) { return export_of("WINMM.DLL", name); }

static inline uint32_t guest_str(const char* s) {
  uint32_t va = sab_guest_strdup(s);
  SAB_CHECK(va != 0);
  return va;
}

static inline const char* guest_cstr(uint32_t va) {
  return (const char*)SAB_G2H(va);
}

static inline uint32_t alloc_guest(uint32_t size, uint32_t align) {
  uint32_t va = sab_guest_alloc(size, align);
  SAB_CHECK(va != 0);
  return va;
}

#endif
