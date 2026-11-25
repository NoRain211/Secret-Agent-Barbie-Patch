/* Logging: stderr plus <game dir>/sab_native.log, unimplemented-once
 * tracking, and fatal diagnostics with a best-effort guest stack walk. */
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE* g_log_file;
static char g_log_path[4096];

char* sab_core_strdup(const char* s) {
  if (s == NULL) return NULL;
  size_t len = strlen(s) + 1;
  char* p = malloc(len);
  if (p == NULL) {
    fputs("sab: out of memory\n", stderr);
    abort();
  }
  memcpy(p, s, len);
  return p;
}

bool sab_core_log_init(const char* directory) {
  pthread_mutex_lock(&g_log_lock);
  if (g_log_file != NULL) {
    fclose(g_log_file);
    g_log_file = NULL;
  }
  g_log_path[0] = '\0';
  if (directory != NULL && directory[0] != '\0') {
    size_t len = strlen(directory);
    if (len > sizeof(g_log_path) - 32) len = sizeof(g_log_path) - 32;
    memcpy(g_log_path, directory, len);
    g_log_path[len] = '\0';
    if (len > 0 && g_log_path[len - 1] != '/') {
      strcat(g_log_path, "/");
    }
    strcat(g_log_path, "sab_native.log");
    g_log_file = fopen(g_log_path, "w");
    if (g_log_file == NULL) {
      fprintf(stderr, "sab: cannot open log file %s\n", g_log_path);
    }
  }
  pthread_mutex_unlock(&g_log_lock);
  return g_log_file != NULL;
}

const char* sab_core_log_path(void) {
  return g_log_path[0] ? g_log_path : NULL;
}

void sab_core_log_line(const char* text) {
  pthread_mutex_lock(&g_log_lock);
  fputs(text, stderr);
  fputc('\n', stderr);
  fflush(stderr);
  if (g_log_file != NULL) {
    fputs(text, g_log_file);
    fputc('\n', g_log_file);
    fflush(g_log_file);
  }
  pthread_mutex_unlock(&g_log_lock);
}

void sab_log(const char* fmt, ...) {
  char buf[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  sab_core_log_line(buf);
}

/* ── sab_unimplemented: once per exact message ──────────────────────────── */

static pthread_mutex_t g_unimpl_lock = PTHREAD_MUTEX_INITIALIZER;
static char** g_unimpl_seen;
static size_t g_unimpl_count;
static size_t g_unimpl_capacity;

void sab_unimplemented(const char* what) {
  if (what == NULL) what = "(null)";
  bool first = false;
  pthread_mutex_lock(&g_unimpl_lock);
  size_t i;
  for (i = 0; i < g_unimpl_count; ++i) {
    if (strcmp(g_unimpl_seen[i], what) == 0) break;
  }
  if (i == g_unimpl_count) {
    if (g_unimpl_count == g_unimpl_capacity) {
      size_t cap = g_unimpl_capacity ? g_unimpl_capacity * 2 : 32;
      char** seen = realloc(g_unimpl_seen, cap * sizeof(*seen));
      if (seen != NULL) {
        g_unimpl_seen = seen;
        g_unimpl_capacity = cap;
      }
    }
    if (g_unimpl_count < g_unimpl_capacity) {
      g_unimpl_seen[g_unimpl_count++] = sab_core_strdup(what);
      first = true;
    }
  }
  pthread_mutex_unlock(&g_unimpl_lock);
  if (first) sab_log("unimplemented: %s", what);
}

/* ── Fatal diagnostics ──────────────────────────────────────────────────── */

static bool plausible_stack_word(uint32_t va) {
  return sab_core_va_is_code(va);
}

static void print_guest_backtrace(uint32_t esp) {
  if (g_mem == NULL || esp < SAB_STACK_BASE || esp >= SAB_STACK_TOP ||
      !sab_core_mem_accessible(esp, 4, SAB_PAGE_READONLY)) {
    sab_log("guest backtrace: esp 0x%08x is not readable guest stack", esp);
    return;
  }
  sab_log("guest backtrace (esp=0x%08x):", esp);
  unsigned shown = 0;
  for (unsigned i = 0; i < 512 && shown < 24; ++i) {
    uint64_t slot = (uint64_t)esp + i * 4u;
    if (slot + 4 > SAB_STACK_TOP) break;
    if (!sab_core_mem_accessible((uint32_t)slot, 4, SAB_PAGE_READONLY)) break;
    uint32_t value = sab_rd32((uint32_t)slot);
    if (!plausible_stack_word(value)) continue;
    sab_log("  [esp+0x%03x] 0x%08x (nearest function 0x%08x)", i * 4u, value,
            sab_core_nearest_recomp(value));
    ++shown;
  }
  if (shown == 0) sab_log("  (no return addresses found in code)");
}

_Noreturn void sab_fatal(const char* fmt, ...) {
  char message[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(message, sizeof(message), fmt, ap);
  va_end(ap);

  sab_log("fatal: %s", message);
  uint32_t caller = 0;
  if (g_mem != NULL && g_esp >= SAB_STACK_BASE && g_esp + 4 <= SAB_STACK_TOP) {
    caller = sab_rd32(g_esp);
  }
  sab_log("fatal: g_esp=0x%08x caller=0x%08x nearest_recompiled=0x%08x", g_esp,
          caller, sab_core_nearest_recomp(caller));
  print_guest_backtrace(g_esp);
  abort();
}
