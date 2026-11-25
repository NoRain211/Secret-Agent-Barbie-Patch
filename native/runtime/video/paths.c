#include "paths.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "sab/guest.h"

uint32_t video_guest_string(uint32_t va, char* out, size_t cap) {
  if (cap == 0) return 0;
  if (!va) {
    out[0] = 0;
    return 0;
  }
  size_t n = 0;
  while (n + 1 < cap) {
    if (va + n >= 0xFFFFFFF0u) break;
    char c = (char)sab_rd8(va + (uint32_t)n);
    out[n++] = c;
    if (c == 0) return (uint32_t)(n - 1);
  }
  out[cap - 1] = 0;
  return (uint32_t)(cap - 1);
}

static void utf8_put(char* out, size_t cap, size_t* n, uint32_t cp) {
  if (cp < 0x80) {
    if (*n + 1 < cap) out[(*n)++] = (char)cp;
  } else if (cp < 0x800) {
    if (*n + 2 < cap) {
      out[(*n)++] = (char)(0xC0 | (cp >> 6));
      out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    }
  } else if (cp < 0x10000) {
    if (*n + 3 < cap) {
      out[(*n)++] = (char)(0xE0 | (cp >> 12));
      out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
      out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    }
  } else {
    if (*n + 4 < cap) {
      out[(*n)++] = (char)(0xF0 | (cp >> 18));
      out[(*n)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
      out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
      out[(*n)++] = (char)(0x80 | (cp & 0x3F));
    }
  }
}

bool video_guest_wide_to_utf8(uint32_t va, char* out, size_t cap) {
  if (!va || !out || cap == 0) return false;
  size_t n = 0;
  uint32_t i = 0;
  for (;;) {
    if (i > 0x3FFFFFu) break;
    uint16_t w = sab_rd16(va + i * 2u);
    i++;
    if (w == 0) {
      out[n] = 0;
      return true;
    }
    uint32_t cp = w;
    if (w >= 0xD800 && w <= 0xDBFF) {
      uint16_t lo = sab_rd16(va + i * 2u);
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        cp = 0x10000u + (((uint32_t)w - 0xD800u) << 10) +
             ((uint32_t)lo - 0xDC00u);
        i++;
      } else {
        cp = 0xFFFD;
      }
    } else if (w >= 0xDC00 && w <= 0xDFFF) {
      cp = 0xFFFD;
    }
    utf8_put(out, cap, &n, cp);
  }
  out[n] = 0;
  return false;
}

static bool file_readable(const char* path) { return access(path, R_OK) == 0; }

static void normalize_element(const char* in, char* out, size_t cap) {
  if (cap == 0) return;
  size_t n = 0;
  const char* p = in;
  while (*p == ' ' || *p == '\t') p++;
  size_t len = strlen(p);
  while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
  for (size_t i = 0; i < len && n + 1 < cap; ++i) {
    char c = p[i];
    if (c == '\\') c = '/';
    out[n++] = c;
  }
  out[n] = 0;
  /* Strip surrounding double quotes. */
  if (n >= 2 && out[0] == '"' && out[n - 1] == '"') {
    memmove(out, out + 1, n - 2);
    out[n - 2] = 0;
    n -= 2;
  }
  /* Strip a Windows drive prefix. */
  size_t start = 0;
  if (n >= 2 && isalpha((unsigned char)out[0]) && out[1] == ':') start = 2;
  while (start < n && out[start] == '/') start++;
  if (start >= n) {
    out[0] = 0;
    return;
  }
  if (n - start >= 12 && strncasecmp(out + start, "secretagent/", 12) == 0)
    start += 12;
  if (start > 0) {
    memmove(out, out + start, n - start + 1);
    n -= start;
  }
}

bool video_resolve_relative(const char* base, const char* rel, char* out,
                            size_t cap) {
  char cur[4096];
  if (snprintf(cur, sizeof(cur), "%s", base) >= (int)sizeof(cur)) return false;
  const char* p = rel;
  while (*p) {
    while (*p == '/') p++;
    if (!*p) break;
    const char* slash = strchr(p, '/');
    size_t n = slash ? (size_t)(slash - p) : strlen(p);
    if (n == 1 && p[0] == '.') {
      p = slash ? slash + 1 : p + n;
      continue;
    }
    if (n == 2 && p[0] == '.' && p[1] == '.') return false;
    char comp[512];
    if (n == 0 || n >= sizeof(comp)) return false;
    memcpy(comp, p, n);
    comp[n] = 0;
    char next[4096];
    if (snprintf(next, sizeof(next), "%s/%s", cur, comp) >= (int)sizeof(next))
      return false;
    if (file_readable(next)) {
      snprintf(cur, sizeof(cur), "%s", next);
    } else {
      DIR* dir = opendir(cur);
      if (!dir) return false;
      char match[512];
      bool found = false;
      struct dirent* ent;
      while ((ent = readdir(dir)) != NULL) {
        if (strcasecmp(ent->d_name, comp) == 0) {
          snprintf(match, sizeof(match), "%s", ent->d_name);
          found = true;
          break;
        }
      }
      closedir(dir);
      if (!found) return false;
      if (snprintf(next, sizeof(next), "%s/%s", cur, match) >= (int)sizeof(next))
        return false;
      snprintf(cur, sizeof(cur), "%s", next);
    }
    p = slash ? slash + 1 : p + n;
  }
  if (snprintf(out, cap, "%s", cur) >= (int)cap) return false;
  return file_readable(out);
}

/* Tries `norm` under the game directory, then under Video/.  Returns true and
 * the resolved host path on success. */
static bool try_under_base(const char* base, const char* norm, char* out,
                           size_t cap) {
  if (!norm[0]) return false;
  if (video_resolve_relative(base, norm, out, cap)) return true;
  if (strncasecmp(norm, "video/", 6) != 0) {
    char with_video[2100];
    if (snprintf(with_video, sizeof(with_video), "Video/%s", norm) <
        (int)sizeof(with_video)) {
      if (video_resolve_relative(base, with_video, out, cap)) return true;
    }
  }
  return false;
}

bool video_resolve_path(const char* raw, char* out, size_t cap) {
  if (!raw || !*raw || !out || cap == 0) return false;
  if (file_readable(raw)) {
    snprintf(out, cap, "%s", raw);
    return true;
  }
  char norm[2048];
  normalize_element(raw, norm, sizeof(norm));
  if (!norm[0]) return false;
  const char* base = getenv("SAB_GAME_DIR");
  if (!base || !*base) base = ".";
  if (try_under_base(base, norm, out, cap)) return true;

  /* Absolute Windows paths may come from a different install prefix (for
   * example "C:/Program Files/Secret Agent Barbie/Video/INTRO.avi").  Try the
   * suffix after the last "video/" component, and finally the bare name. */
  const char* last_video = NULL;
  for (const char* q = norm; *q; ++q) {
    if (strncasecmp(q, "video/", 6) == 0) last_video = q;
  }
  if (last_video && try_under_base(base, last_video, out, cap)) return true;
  const char* slash = strrchr(norm, '/');
  if (slash && try_under_base(base, slash + 1, out, cap)) return true;

  /* Script data sometimes stores the stem without an extension. */
  const char* base_name = slash ? slash + 1 : norm;
  if (!strchr(base_name, '.')) {
    char with_ext[2100];
    if (snprintf(with_ext, sizeof(with_ext), "%s.avi", norm) <
        (int)sizeof(with_ext)) {
      if (try_under_base(base, with_ext, out, cap)) return true;
    }
  }
  return false;
}

bool video_resolve_wide_path(uint32_t wide_va, char* out, size_t cap) {
  char utf8[2048];
  if (!video_guest_wide_to_utf8(wide_va, utf8, sizeof(utf8))) return false;
  return video_resolve_path(utf8, out, cap);
}

bool video_find_subdir(const char* base, const char* name, char* out,
                       size_t cap) {
  if (!base || !name || !out) return false;
  DIR* dir = opendir(base);
  if (!dir) return false;
  bool found = false;
  struct dirent* ent;
  while ((ent = readdir(dir)) != NULL) {
    if (ent->d_name[0] == '.') continue;
    if (strcasecmp(ent->d_name, name) != 0) continue;
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/%s", base, ent->d_name) <
        (int)sizeof(path)) {
      /* Confirm it is a directory. */
      DIR* sub = opendir(path);
      if (sub) {
        closedir(sub);
        snprintf(out, cap, "%s", path);
        found = true;
        break;
      }
    }
  }
  closedir(dir);
  return found;
}
