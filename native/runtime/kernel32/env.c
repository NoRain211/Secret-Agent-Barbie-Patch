/* Command line, STARTUPINFO and environment blocks. */
#include "internal.h"

#include <errno.h>
#include <stdlib.h>

extern char** environ;

static uint32_t g_cmdline_va;
static uint32_t g_env_a;
static uint32_t g_env_w;

void k32_env_reset_cache(void) {
  if (g_env_a != 0) sab_guest_free(g_env_a);
  if (g_env_w != 0) sab_guest_free(g_env_w);
  g_env_a = 0;
  g_env_w = 0;
}

void k32_GetCommandLineA(void) {
  if (g_cmdline_va == 0) {
    g_cmdline_va = sab_guest_strdup("C:\\SecretAgent\\SecretAgent.exe");
  }
  g_eax = g_cmdline_va;
}

void k32_GetStartupInfoA(void) {
  uint32_t out = ARG(0);
  if (out == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    return;
  }
  memset(SAB_G2H(out), 0, 68);
  sab_wr32(out + 0, 68);
  sab_wr32(out + 44, STARTF_USESHOWWINDOW);
  sab_wr16(out + 48, SW_SHOWNORMAL);
  sab_wr32(out + 56, k32_std_handle_get(0));
  sab_wr32(out + 60, k32_std_handle_get(1));
  sab_wr32(out + 64, k32_std_handle_get(2));
}

const char* k32_env_get(const char* name) {
  if (name == NULL || name[0] == '\0') return NULL;
  size_t name_len = strcspn(name, "=");
  for (char** p = environ; p != NULL && *p != NULL; ++p) {
    const char* entry = *p;
    if (k32_strnicmp(entry, name, name_len) == 0 && entry[name_len] == '=') {
      return entry + name_len + 1;
    }
  }
  return NULL;
}

static int env_compare(const void* a, const void* b) {
  const char* sa = *(const char* const*)a;
  const char* sb = *(const char* const*)b;
  size_t la = strcspn(sa, "=");
  size_t lb = strcspn(sb, "=");
  size_t n = la < lb ? la : lb;
  int c = k32_strnicmp(sa, sb, n);
  if (c != 0) return c;
  return la < lb ? -1 : (la > lb ? 1 : 0);
}

static uint32_t build_env_a(void) {
  if (g_env_a != 0) return g_env_a;
  size_t count = 0;
  for (char** p = environ; p != NULL && *p != NULL; ++p) {
    const char* e = *p;
    if (e[0] != '\0' && strchr(e, '=') != NULL) ++count;
  }
  const char** list = calloc(count ? count : 1, sizeof(*list));
  if (list == NULL) return 0;
  size_t n = 0;
  for (char** p = environ; p != NULL && *p != NULL; ++p) {
    const char* e = *p;
    if (e[0] != '\0' && strchr(e, '=') != NULL) list[n++] = e;
  }
  qsort(list, n, sizeof(*list), env_compare);
  size_t bytes = 2; /* empty environment is still a double NUL */
  for (size_t i = 0; i < n; ++i) bytes += strlen(list[i]) + 1;
  if (bytes > 0x1000000u) {
    free(list);
    return 0;
  }
  uint32_t block = sab_guest_alloc((uint32_t)bytes, 1);
  if (block == 0) {
    free(list);
    return 0;
  }
  uint32_t at = 0;
  for (size_t i = 0; i < n; ++i) {
    size_t len = strlen(list[i]);
    memcpy(SAB_G2H(block + at), list[i], len);
    at += (uint32_t)len;
    sab_wr8(block + at, 0);
    ++at;
  }
  sab_wr8(block + at, 0);
  free(list);
  g_env_a = block;
  return block;
}

static uint32_t build_env_w(void) {
  if (g_env_w != 0) return g_env_w;
  uint32_t a = build_env_a();
  if (a == 0) return 0;
  const char* p = (const char*)SAB_G2H(a);
  size_t chars = 1;
  for (size_t i = 0; p[i] != '\0' || p[i + 1] != '\0'; ++i) ++chars;
  uint32_t block = sab_guest_alloc((uint32_t)((chars + 1) * 2u), 2);
  if (block == 0) return 0;
  uint32_t out = 0;
  for (size_t i = 0; i < chars; ++i) {
    sab_wr16(block + out, (uint16_t)(uint8_t)p[i]);
    out += 2;
  }
  sab_wr16(block + out, 0);
  g_env_w = block;
  return block;
}

void k32_GetEnvironmentStrings(void) {
  k32_path_init();
  g_eax = build_env_a();
  if (g_eax == 0) k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
}

void k32_GetEnvironmentStringsW(void) {
  k32_path_init();
  g_eax = build_env_w();
  if (g_eax == 0) k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
}

void k32_FreeEnvironmentStringsA(void) { g_eax = 1; }

void k32_FreeEnvironmentStringsW(void) { g_eax = 1; }

void k32_GetEnvironmentVariableA(void) {
  uint32_t name_va = ARG(0);
  uint32_t buffer = ARG(1);
  uint32_t size = ARG(2);
  if (name_va == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  const char* name = (const char*)SAB_G2H(name_va);
  const char* value = k32_env_get(name);
  if (value == NULL) {
    k32_set_last_error(ERROR_ENVVAR_NOT_FOUND);
    g_eax = 0;
    return;
  }
  uint32_t len = (uint32_t)strlen(value);
  uint32_t required = len + 1;
  if (size == 0) {
    g_eax = required;
    return;
  }
  if (buffer == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (size < required) {
    k32_set_last_error(ERROR_MORE_DATA);
    g_eax = required;
    return;
  }
  memcpy(SAB_G2H(buffer), value, len + 1);
  g_eax = len;
}

void k32_SetEnvironmentVariableA(void) {
  uint32_t name_va = ARG(0);
  uint32_t value_va = ARG(1);
  if (name_va == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  const char* name = (const char*)SAB_G2H(name_va);
  if (name[0] == '\0' || strchr(name, '=') != NULL) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  const char* value = value_va ? (const char*)SAB_G2H(value_va) : NULL;
  size_t name_len = strlen(name);
  char existing[1024];
  existing[0] = '\0';
  for (char** p = environ; p != NULL && *p != NULL; ++p) {
    const char* entry = *p;
    if (k32_strnicmp(entry, name, name_len) == 0 && entry[name_len] == '=') {
      size_t len = strcspn(entry, "=");
      if (len < sizeof(existing)) {
        memcpy(existing, entry, len);
        existing[len] = '\0';
      }
      break;
    }
  }
  const char* key = existing[0] != '\0' ? existing : name;
  int rc;
  if (value == NULL) {
    if (existing[0] == '\0') {
      g_eax = 1;
      k32_env_reset_cache();
      return;
    }
    rc = unsetenv(key);
  } else {
    rc = setenv(key, value, 1);
  }
  if (rc != 0) {
    k32_set_last_error(errno == ENOMEM ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  k32_env_reset_cache();
  g_eax = 1;
}
