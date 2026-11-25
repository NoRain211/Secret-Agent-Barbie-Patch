/* Guest path mapping.
 *
 * The game believes it is installed in C:\SecretAgent with the CD in D:.
 * Both locations (and D:\ root) are served from one host directory, the game
 * directory. Lookups are case-insensitive because the game uses mixed-case
 * names while the host file system is case-sensitive. Components that would
 * escape the game directory ("..") are rejected.
 */
#include "internal.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sab_kernel32.h"

#define GUEST_PATH_MAX 1024
#define MAX_COMPONENTS 64
#define COMPONENT_MAX 256

static char g_game_dir[4096];
static bool g_path_initialised;
static char g_guest_cwd[GUEST_PATH_MAX] = "C:\\SecretAgent";

static void strip_trailing_slashes(char* path) {
  size_t n = strlen(path);
  while (n > 1 && path[n - 1] == '/') path[--n] = '\0';
}

static void set_game_dir(const char* host_dir) {
  char resolved[4096];
  if (host_dir == NULL || host_dir[0] == '\0') {
    if (getenv("SAB_GAME_DIR") != NULL && getenv("SAB_GAME_DIR")[0] != '\0') {
      host_dir = getenv("SAB_GAME_DIR");
    } else if (getcwd(resolved, sizeof(resolved)) != NULL) {
      host_dir = resolved;
    } else {
      host_dir = ".";
    }
  }
  if (realpath(host_dir, resolved) != NULL) {
    snprintf(g_game_dir, sizeof(g_game_dir), "%s", resolved);
  } else {
    snprintf(g_game_dir, sizeof(g_game_dir), "%s", host_dir);
  }
  strip_trailing_slashes(g_game_dir);
  snprintf(g_guest_cwd, sizeof(g_guest_cwd), "C:\\SecretAgent");
}

void k32_path_init(void) {
  if (g_path_initialised) return;
  g_path_initialised = true;
  set_game_dir(NULL);
}

void sab_kernel32_set_game_dir(const char* host_dir) {
  k32_path_init();
  set_game_dir(host_dir);
}

const char* k32_game_dir(void) {
  k32_path_init();
  return g_game_dir;
}

const char* k32_guest_cwd(void) {
  k32_path_init();
  return g_guest_cwd;
}

void k32_set_guest_cwd_relative(const char* rel) {
  if (rel == NULL || rel[0] == '\0') {
    snprintf(g_guest_cwd, sizeof(g_guest_cwd), "C:\\SecretAgent");
    return;
  }
  snprintf(g_guest_cwd, sizeof(g_guest_cwd), "C:\\SecretAgent\\%s", rel);
}

/* ── ASCII-only case folding ───────────────────────────────────────────── */
static unsigned char ascii_lower(unsigned char c) {
  return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

int k32_stricmp(const char* a, const char* b) {
  while (*a && *b) {
    unsigned char ca = ascii_lower((unsigned char)*a);
    unsigned char cb = ascii_lower((unsigned char)*b);
    if (ca != cb) return ca < cb ? -1 : 1;
    ++a;
    ++b;
  }
  if (*a == *b) return 0;
  return *a ? 1 : -1;
}

int k32_strnicmp(const char* a, const char* b, size_t n) {
  while (n > 0 && *a && *b) {
    unsigned char ca = ascii_lower((unsigned char)*a);
    unsigned char cb = ascii_lower((unsigned char)*b);
    if (ca != cb) return ca < cb ? -1 : 1;
    ++a;
    ++b;
    --n;
  }
  if (n == 0) return 0;
  if (*a == *b) return 0;
  return *a ? 1 : -1;
}

bool k32_wildcard_match(const char* pattern, const char* name) {
  if (k32_stricmp(pattern, "*.*") == 0) return true;
  while (*pattern) {
    if (*pattern == '*') {
      while (*pattern == '*') ++pattern;
      if (*pattern == '\0') return true;
      for (const char* p = name;; ++p) {
        if (k32_wildcard_match(pattern, p)) return true;
        if (*p == '\0') return false;
      }
    }
    if (*pattern == '?') {
      if (*name == '\0') return false;
      ++pattern;
      ++name;
      continue;
    }
    if (*name == '\0') return false;
    if (ascii_lower((unsigned char)*pattern) != ascii_lower((unsigned char)*name)) {
      return false;
    }
    ++pattern;
    ++name;
  }
  return *name == '\0';
}

/* Finds `name` in `dir` ignoring case. Returns the on-disk spelling. */
static bool find_entry_ci(const char* dir, const char* name, char* actual,
                          size_t actual_cap) {
  DIR* d = opendir(dir);
  if (d == NULL) return false;
  bool found = false;
  struct dirent* ent;
  while ((ent = readdir(d)) != NULL) {
    if (strcmp(ent->d_name, name) == 0) {
      snprintf(actual, actual_cap, "%s", ent->d_name);
      found = true;
      break;
    }
    if (!found && k32_stricmp(ent->d_name, name) == 0) {
      snprintf(actual, actual_cap, "%s", ent->d_name);
      found = true;
    }
  }
  closedir(d);
  return found;
}

static uint32_t split_components(const char* path, char comps[MAX_COMPONENTS][COMPONENT_MAX],
                                 int* count_out) {
  int count = 0;
  const char* p = path;
  while (*p) {
    while (*p == '\\') ++p;
    if (*p == '\0') break;
    const char* start = p;
    while (*p && *p != '\\') ++p;
    size_t len = (size_t)(p - start);
    if (len == 0) continue;
    if (len == 1 && start[0] == '.') continue;
    if (len == 2 && start[0] == '.' && start[1] == '.') {
      if (count == 0) return ERROR_ACCESS_DENIED;
      --count;
      continue;
    }
    if (len >= COMPONENT_MAX) return ERROR_FILENAME_EXCED_RANGE;
    if (count >= MAX_COMPONENTS) return ERROR_FILENAME_EXCED_RANGE;
    for (size_t i = 0; i < len; ++i) {
      if (start[i] == ':') return ERROR_INVALID_NAME;
    }
    memcpy(comps[count], start, len);
    comps[count][len] = '\0';
    ++count;
  }
  *count_out = count;
  return ERROR_SUCCESS;
}

static uint32_t path_map_depth(const char* guest_path, bool allow_missing_leaf,
                               char* host_out, size_t host_cap, char* rel_out,
                               size_t rel_cap, int depth) {
  if (guest_path == NULL || guest_path[0] == '\0') return ERROR_INVALID_PARAMETER;
  if (strlen(guest_path) >= GUEST_PATH_MAX) return ERROR_FILENAME_EXCED_RANGE;

  char work[GUEST_PATH_MAX];
  snprintf(work, sizeof(work), "%s", guest_path);
  for (char* q = work; *q; ++q) {
    if (*q == '/') *q = '\\';
  }

  const char* p;
  if (((work[0] >= 'A' && work[0] <= 'Z') || (work[0] >= 'a' && work[0] <= 'z')) &&
      work[1] == ':') {
    char drive = (char)toupper((unsigned char)work[0]);
    if (drive != 'C' && drive != 'D') return ERROR_INVALID_DRIVE;
    p = work + 2;
    if (*p == '\\') ++p;
    if (k32_strnicmp(p, "SecretAgent", 11) == 0 &&
        (p[11] == '\\' || p[11] == '\0')) {
      p += 11;
      if (*p == '\\') ++p;
    }
  } else if (work[0] == '\\') {
    p = work + 1;
    if (k32_strnicmp(p, "SecretAgent", 11) == 0 &&
        (p[11] == '\\' || p[11] == '\0')) {
      p += 11;
      if (*p == '\\') ++p;
    }
  } else {
    /* Relative to the guest current directory. */
    if (depth > 2) return ERROR_INVALID_NAME;
    char combined[GUEST_PATH_MAX * 2];
    int n = snprintf(combined, sizeof(combined), "%s\\%s", k32_guest_cwd(), work);
    if (n < 0 || (size_t)n >= sizeof(combined)) return ERROR_FILENAME_EXCED_RANGE;
    return path_map_depth(combined, allow_missing_leaf, host_out, host_cap, rel_out,
                          rel_cap, depth + 1);
  }

  char comps[MAX_COMPONENTS][COMPONENT_MAX];
  int ncomp = 0;
  uint32_t err = split_components(p, comps, &ncomp);
  if (err != ERROR_SUCCESS) return err;

  if (rel_out != NULL && rel_cap > 0) {
    size_t pos = 0;
    rel_out[0] = '\0';
    for (int i = 0; i < ncomp; ++i) {
      size_t len = strlen(comps[i]);
      if (pos + (pos ? 1 : 0) + len + 1 > rel_cap) return ERROR_FILENAME_EXCED_RANGE;
      if (pos) rel_out[pos++] = '\\';
      memcpy(rel_out + pos, comps[i], len);
      pos += len;
      rel_out[pos] = '\0';
    }
  }

  if (host_out == NULL || host_cap == 0) return ERROR_INVALID_PARAMETER;
  const char* base = k32_game_dir();
  if (strlen(base) + 2 >= host_cap) return ERROR_FILENAME_EXCED_RANGE;
  snprintf(host_out, host_cap, "%s", base);

  for (int i = 0; i < ncomp; ++i) {
    char candidate[4096];
    int n = snprintf(candidate, sizeof(candidate), "%s/%s", host_out, comps[i]);
    if (n < 0 || (size_t)n >= sizeof(candidate)) return ERROR_FILENAME_EXCED_RANGE;
    struct stat st;
    if (lstat(candidate, &st) == 0) {
      snprintf(host_out, host_cap, "%s", candidate);
      continue;
    }
    char actual[COMPONENT_MAX];
    if (find_entry_ci(host_out, comps[i], actual, sizeof(actual))) {
      n = snprintf(candidate, sizeof(candidate), "%s/%s", host_out, actual);
      if (n < 0 || (size_t)n >= sizeof(candidate)) return ERROR_FILENAME_EXCED_RANGE;
      snprintf(host_out, host_cap, "%s", candidate);
      continue;
    }
    if (i == ncomp - 1 && allow_missing_leaf) {
      /* Keep the caller's spelling; the create call will make it. */
      snprintf(host_out, host_cap, "%s", candidate);
      continue;
    }
    return (i == ncomp - 1) ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND;
  }
  return ERROR_SUCCESS;
}

uint32_t k32_path_map(const char* guest_path, bool allow_missing_leaf, char* host_out,
                      size_t host_cap, char* rel_out, size_t rel_cap) {
  k32_path_init();
  return path_map_depth(guest_path, allow_missing_leaf, host_out, host_cap, rel_out,
                        rel_cap, 0);
}
