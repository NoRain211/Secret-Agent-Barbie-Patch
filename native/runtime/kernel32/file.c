/* File, handle, directory and memory-mapped-file APIs. */
#include "internal.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MAX_HANDLES 1024
#define HANDLE_BASE 0x00000100u
#define MAX_MAPPINGS 64
#define MAX_VIEWS 1024
#define VIEW_BASE 0x40000000u
#define VIEW_LIMIT 0x50000000u
#define VIEW_ALIGN 0x10000u

/* Provided by runtime/core (absent under sab_fake_core, whose guest memory is
 * all accessible): view pages must be committed before they are touched. */
extern bool sab_guest_commit(uint32_t va, uint32_t size) __attribute__((weak));
extern bool sab_guest_release(uint32_t va) __attribute__((weak));

struct mapping {
  bool used;
  int fd; /* -1 for a page-file mapping */
  uint64_t size;
  uint32_t protect;
};

struct view {
  bool used;
  uint32_t base;
  uint32_t size;
  int fd;
  uint64_t offset;
  bool writable;
};

struct free_range {
  uint32_t base;
  uint32_t size;
};

static struct k32_handle g_handles[MAX_HANDLES];
static struct mapping g_mappings[MAX_MAPPINGS];
static struct view g_views[MAX_VIEWS];
static struct free_range g_view_free[MAX_VIEWS + 16];
static size_t g_view_free_count;
static uint32_t g_std_handles[3];
static bool g_handles_initialised;

static void views_init(void) {
  if (g_view_free_count != 0) return;
  g_view_free[0].base = VIEW_BASE;
  g_view_free[0].size = VIEW_LIMIT - VIEW_BASE;
  g_view_free_count = 1;
}

static uint32_t view_alloc(uint32_t size) {
  views_init();
  if (size == 0) return 0;
  uint32_t rounded = (size + VIEW_ALIGN - 1u) & ~(VIEW_ALIGN - 1u);
  if (rounded < size) return 0;
  for (size_t i = 0; i < g_view_free_count; ++i) {
    if (g_view_free[i].size < rounded) continue;
    uint32_t base = g_view_free[i].base;
    if (sab_guest_commit != NULL && !sab_guest_commit(base, rounded)) return 0;
    g_view_free[i].base += rounded;
    g_view_free[i].size -= rounded;
    if (g_view_free[i].size == 0) {
      memmove(&g_view_free[i], &g_view_free[i + 1],
              (g_view_free_count - i - 1) * sizeof(g_view_free[0]));
      --g_view_free_count;
    }
    return base;
  }
  return 0;
}

static void view_free(uint32_t base, uint32_t size) {
  uint32_t rounded = (size + VIEW_ALIGN - 1u) & ~(VIEW_ALIGN - 1u);
  if (sab_guest_release != NULL) (void)sab_guest_release(base);
  if (g_view_free_count >= sizeof(g_view_free) / sizeof(g_view_free[0])) return;
  size_t i = g_view_free_count++;
  g_view_free[i].base = base;
  g_view_free[i].size = rounded;
  /* Keep sorted and coalesce adjacent ranges. */
  for (size_t j = i; j > 0 && g_view_free[j - 1].base > g_view_free[j].base; --j) {
    struct free_range tmp = g_view_free[j];
    g_view_free[j] = g_view_free[j - 1];
    g_view_free[j - 1] = tmp;
  }
  for (size_t j = 0; j + 1 < g_view_free_count;) {
    if (g_view_free[j].base + g_view_free[j].size == g_view_free[j + 1].base) {
      g_view_free[j].size += g_view_free[j + 1].size;
      memmove(&g_view_free[j + 1], &g_view_free[j + 2],
              (g_view_free_count - j - 2) * sizeof(g_view_free[0]));
      --g_view_free_count;
    } else {
      ++j;
    }
  }
}

static struct view* view_find(uint32_t va) {
  for (int i = 0; i < MAX_VIEWS; ++i) {
    if (g_views[i].used && va >= g_views[i].base &&
        (uint64_t)va < (uint64_t)g_views[i].base + g_views[i].size) {
      return &g_views[i];
    }
  }
  return NULL;
}

bool k32_view_covers(uint32_t va, uint32_t size) {
  if (size == 0) return false;
  for (int i = 0; i < MAX_VIEWS; ++i) {
    if (!g_views[i].used) continue;
    uint64_t begin = g_views[i].base;
    uint64_t end = begin + g_views[i].size;
    if (va >= begin && (uint64_t)va + size <= end) return true;
  }
  return false;
}

static struct mapping* mapping_at(uint32_t index) {
  if (index >= MAX_MAPPINGS || !g_mappings[index].used) return NULL;
  return &g_mappings[index];
}

static void handles_init(void) {
  if (g_handles_initialised) return;
  g_handles_initialised = true;
  for (int i = 0; i < 3; ++i) {
    uint32_t h = k32_handle_new(K32_HANDLE_CONSOLE);
    struct k32_handle* entry = k32_handle_lookup(h);
    if (entry != NULL) entry->aux = (uint32_t)i;
    g_std_handles[i] = h;
  }
}

struct k32_handle* k32_handle_lookup(uint32_t handle) {
  if (handle < HANDLE_BASE) return NULL;
  uint32_t index = (handle - HANDLE_BASE) / 4u;
  if ((handle - HANDLE_BASE) % 4u != 0 || index >= MAX_HANDLES) return NULL;
  if (g_handles[index].type == K32_HANDLE_FREE) return NULL;
  return &g_handles[index];
}

uint32_t k32_handle_new(enum k32_handle_type type) {
  for (uint32_t i = 0; i < MAX_HANDLES; ++i) {
    if (g_handles[i].type != K32_HANDLE_FREE) continue;
    memset(&g_handles[i], 0, sizeof(g_handles[i]));
    g_handles[i].type = type;
    g_handles[i].fd = -1;
    return HANDLE_BASE + i * 4u;
  }
  return 0;
}

uint32_t k32_std_handle_get(int which) {
  handles_init();
  if (which < 0 || which > 2) return K32_INVALID_HANDLE_VALUE;
  return g_std_handles[which];
}

bool k32_std_handle_set(int which, uint32_t handle) {
  handles_init();
  if (which < 0 || which > 2) return false;
  if (handle != 0 && k32_handle_lookup(handle) == NULL) return false;
  g_std_handles[which] = handle;
  return true;
}

void k32_handle_close(uint32_t handle) {
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL) return;
  if (h->type == K32_HANDLE_FILE && h->fd >= 0) close(h->fd);
  if (h->type == K32_HANDLE_MAPPING && h->aux < MAX_MAPPINGS) {
    struct mapping* m = &g_mappings[h->aux];
    if (m->used && m->fd >= 0) close(m->fd);
    if (m->used) m->used = false;
  }
  if (h->type == K32_HANDLE_CONSOLE && h->aux < 3) {
    g_std_handles[h->aux] = 0;
  }
  memset(h, 0, sizeof(*h));
  h->type = K32_HANDLE_FREE;
  h->fd = -1;
}

/* ── Small helpers ────────────────────────────────────────────────────── */
static uint32_t errno_win32(int err) {
  switch (err) {
    case 0: return ERROR_SUCCESS;
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EEXIST: return ERROR_FILE_EXISTS;
    case EACCES:
    case EPERM:
    case EISDIR:
    case EROFS: return ERROR_ACCESS_DENIED;
    case ENOSPC: return ERROR_DISK_FULL;
    case EMFILE:
    case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
    case ENAMETOOLONG: return ERROR_FILENAME_EXCED_RANGE;
    case EBADF: return ERROR_INVALID_HANDLE;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    case EINTR: return ERROR_READ_FAULT;
    default: return ERROR_GEN_FAILURE;
  }
}

static void filetime_from_unix(struct k32_filetime* ft, int64_t sec, long nsec) {
  if (sec < -11644473600LL) sec = -11644473600LL;
  uint64_t t = (uint64_t)(sec + 11644473600LL) * 10000000ULL;
  if (nsec > 0) t += (uint64_t)nsec / 100u;
  ft->low = (uint32_t)t;
  ft->high = (uint32_t)(t >> 32);
}

static uint32_t attributes_from_stat(const struct stat* st) {
  uint32_t attrs;
  if (S_ISDIR(st->st_mode)) {
    attrs = FILE_ATTRIBUTE_DIRECTORY;
  } else {
    attrs = FILE_ATTRIBUTE_ARCHIVE;
  }
  if ((st->st_mode & 0222) == 0) attrs |= FILE_ATTRIBUTE_READONLY;
  return attrs;
}

static void write_find_data(const char* name, const struct stat* st, uint32_t va) {
  memset(SAB_G2H(va), 0, 320);
  sab_wr32(va + 0, attributes_from_stat(st));
  struct k32_filetime ft;
  filetime_from_unix(&ft, st->st_mtim.tv_sec, st->st_mtim.tv_nsec);
  sab_wr32(va + 4, ft.low);
  sab_wr32(va + 8, ft.high);
  sab_wr32(va + 12, ft.low);
  sab_wr32(va + 16, ft.high);
  sab_wr32(va + 20, ft.low);
  sab_wr32(va + 24, ft.high);
  uint64_t size = (uint64_t)st->st_size;
  sab_wr32(va + 28, (uint32_t)(size >> 32));
  sab_wr32(va + 32, (uint32_t)size);
  k32_copy_to_guest(va + 44, name, K32_MAX_PATH);
  sab_wr8(va + 44 + K32_MAX_PATH, 0); /* cAlternateFileName[0] */
}

/* Copies a guest path into a host buffer, normalising separators. */
static bool read_guest_path(uint32_t va, char* out, size_t cap) {
  if (va == 0) return false;
  const char* s = (const char*)SAB_G2H(va);
  size_t len = strlen(s);
  if (len >= cap) return false;
  memcpy(out, s, len + 1);
  for (size_t i = 0; i < len; ++i) {
    if (out[i] == '/') out[i] = '\\';
  }
  return true;
}

/* ── Handles and standard streams ─────────────────────────────────────── */
void k32_GetStdHandle(void) {
  int32_t which = (int32_t)ARG(0);
  int index;
  if (which == (int32_t)STD_INPUT_HANDLE) {
    index = 0;
  } else if (which == (int32_t)STD_OUTPUT_HANDLE) {
    index = 1;
  } else if (which == (int32_t)STD_ERROR_HANDLE) {
    index = 2;
  } else {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  handles_init();
  g_eax = g_std_handles[index];
}

void k32_SetStdHandle(void) {
  int32_t which = (int32_t)ARG(0);
  uint32_t handle = ARG(1);
  int index;
  if (which == (int32_t)STD_INPUT_HANDLE) {
    index = 0;
  } else if (which == (int32_t)STD_OUTPUT_HANDLE) {
    index = 1;
  } else if (which == (int32_t)STD_ERROR_HANDLE) {
    index = 2;
  } else {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (!k32_std_handle_set(index, handle)) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  g_eax = 1;
}

void k32_GetFileType(void) {
  uint32_t handle = ARG(0);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = FILE_TYPE_UNKNOWN;
    return;
  }
  switch (h->type) {
    case K32_HANDLE_CONSOLE: g_eax = FILE_TYPE_CHAR; break;
    case K32_HANDLE_FILE:
    case K32_HANDLE_MAPPING: g_eax = FILE_TYPE_DISK; break;
    case K32_HANDLE_FIND: g_eax = FILE_TYPE_DISK; break;
    default: g_eax = FILE_TYPE_UNKNOWN; break;
  }
}

void k32_SetHandleCount(void) {
  g_eax = ARG(0) & 0xFFFFu;
}

void k32_CloseHandle(void) {
  uint32_t handle = ARG(0);
  if (k32_handle_lookup(handle) == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  k32_handle_close(handle);
  g_eax = 1;
}

/* ── Files ────────────────────────────────────────────────────────────── */
void k32_CreateFileA(void) {
  uint32_t name_va = ARG(0);
  uint32_t access = ARG(1);
  uint32_t disposition = ARG(4);
  char guest[1024];
  char host[4096];
  if (!read_guest_path(name_va, guest, sizeof(guest))) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  uint32_t err = k32_path_map(guest, true, host, sizeof(host), NULL, 0);
  if (err != ERROR_SUCCESS) {
    k32_set_last_error(err);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }

  bool want_read = (access & (GENERIC_READ | GENERIC_ALL)) != 0 ||
                   (access & 0x00000001u) != 0;
  bool want_write = (access & (GENERIC_WRITE | GENERIC_ALL)) != 0 ||
                    (access & (FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
  int flags;
  if (want_read && want_write) {
    flags = O_RDWR;
  } else if (want_write) {
    flags = O_WRONLY;
  } else {
    flags = O_RDONLY;
  }

  switch (disposition) {
    case CREATE_NEW: flags |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: flags = O_RDWR | O_CREAT | O_TRUNC; break;
    case OPEN_EXISTING: break;
    case OPEN_ALWAYS: flags = O_RDWR | O_CREAT; break;
    case TRUNCATE_EXISTING: flags = O_RDWR | O_TRUNC; break;
    default:
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = K32_INVALID_HANDLE_VALUE;
      return;
  }
  flags |= O_CLOEXEC;

  struct stat st;
  if (lstat(host, &st) == 0 && S_ISDIR(st.st_mode)) {
    k32_set_last_error(ERROR_ACCESS_DENIED);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }

  int fd = open(host, flags, 0666);
  if (fd < 0) {
    k32_set_last_error(errno_win32(errno));
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  uint32_t handle = k32_handle_new(K32_HANDLE_FILE);
  if (handle == 0) {
    close(fd);
    k32_set_last_error(ERROR_TOO_MANY_OPEN_FILES);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  struct k32_handle* h = k32_handle_lookup(handle);
  h->fd = fd;
  h->readable = want_read;
  h->writable = want_write;
  h->pos = 0;
  snprintf(h->host_path, sizeof(h->host_path), "%s", host);
  g_eax = handle;
}

void k32_ReadFile(void) {
  uint32_t handle = ARG(0);
  uint32_t buffer = ARG(1);
  uint32_t count = ARG(2);
  uint32_t bytes_va = ARG(3);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (bytes_va != 0) sab_wr32(bytes_va, 0);
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (count != 0 && buffer == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (h->type == K32_HANDLE_CONSOLE) {
    if (h->aux != 0) {
      k32_set_last_error(ERROR_INVALID_HANDLE);
      g_eax = 0;
      return;
    }
    if (count == 0) {
      g_eax = 1;
      return;
    }
    ssize_t n;
    do {
      n = read(0, SAB_G2H(buffer), count);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
      k32_set_last_error(ERROR_READ_FAULT);
      g_eax = 0;
      return;
    }
    if (bytes_va != 0) sab_wr32(bytes_va, (uint32_t)n);
    g_eax = 1;
    return;
  }
  if (h->type != K32_HANDLE_FILE || h->fd < 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (!h->readable) {
    k32_set_last_error(ERROR_ACCESS_DENIED);
    g_eax = 0;
    return;
  }
  if (count == 0) {
    g_eax = 1;
    return;
  }
  size_t done = 0;
  while (done < count) {
    ssize_t n = pread(h->fd, (uint8_t*)SAB_G2H(buffer) + done, count - done,
                      (off_t)(h->pos + (int64_t)done));
    if (n < 0) {
      if (errno == EINTR) continue;
      k32_set_last_error(ERROR_READ_FAULT);
      g_eax = 0;
      return;
    }
    if (n == 0) break;
    done += (size_t)n;
  }
  h->pos += (int64_t)done;
  if (bytes_va != 0) sab_wr32(bytes_va, (uint32_t)done);
  g_eax = 1;
}

void k32_WriteFile(void) {
  uint32_t handle = ARG(0);
  uint32_t buffer = ARG(1);
  uint32_t count = ARG(2);
  uint32_t bytes_va = ARG(3);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (bytes_va != 0) sab_wr32(bytes_va, 0);
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (count != 0 && buffer == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (h->type == K32_HANDLE_CONSOLE) {
    if (h->aux == 0) {
      k32_set_last_error(ERROR_INVALID_HANDLE);
      g_eax = 0;
      return;
    }
    int fd = h->aux == 1 ? 1 : 2;
    size_t done = 0;
    while (done < count) {
      ssize_t n = write(fd, (const uint8_t*)SAB_G2H(buffer) + done, count - done);
      if (n < 0) {
        if (errno == EINTR) continue;
        k32_set_last_error(ERROR_WRITE_FAULT);
        g_eax = 0;
        return;
      }
      done += (size_t)n;
    }
    if (bytes_va != 0) sab_wr32(bytes_va, (uint32_t)done);
    g_eax = 1;
    return;
  }
  if (h->type != K32_HANDLE_FILE || h->fd < 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (!h->writable) {
    k32_set_last_error(ERROR_ACCESS_DENIED);
    g_eax = 0;
    return;
  }
  size_t done = 0;
  while (done < count) {
    ssize_t n = pwrite(h->fd, (const uint8_t*)SAB_G2H(buffer) + done, count - done,
                       (off_t)(h->pos + (int64_t)done));
    if (n < 0) {
      if (errno == EINTR) continue;
      k32_set_last_error(ERROR_WRITE_FAULT);
      g_eax = 0;
      return;
    }
    done += (size_t)n;
  }
  h->pos += (int64_t)done;
  if (bytes_va != 0) sab_wr32(bytes_va, (uint32_t)done);
  g_eax = 1;
}

void k32_SetFilePointer(void) {
  uint32_t handle = ARG(0);
  uint32_t low = ARG(1);
  uint32_t high_va = ARG(2);
  uint32_t method = ARG(3);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL || h->type != K32_HANDLE_FILE || h->fd < 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = K32_INVALID_SET_FILE_POINTER;
    return;
  }
  int64_t distance;
  if (high_va != 0) {
    uint64_t v = ((uint64_t)sab_rd32(high_va) << 32) | low;
    distance = (int64_t)v;
  } else {
    distance = (int32_t)low;
  }
  int64_t base;
  if (method == 0) {
    base = 0;
  } else if (method == 1) {
    base = h->pos;
  } else if (method == 2) {
    struct stat st;
    if (fstat(h->fd, &st) != 0) {
      k32_set_last_error(ERROR_INVALID_HANDLE);
      g_eax = K32_INVALID_SET_FILE_POINTER;
      return;
    }
    base = (int64_t)st.st_size;
  } else {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_SET_FILE_POINTER;
    return;
  }
  int64_t next = base + distance;
  if (next < 0) {
    k32_set_last_error(ERROR_NEGATIVE_SEEK);
    g_eax = K32_INVALID_SET_FILE_POINTER;
    return;
  }
  h->pos = next;
  if (high_va != 0) sab_wr32(high_va, (uint32_t)((uint64_t)next >> 32));
  k32_set_last_error(ERROR_SUCCESS);
  g_eax = (uint32_t)next;
}

void k32_GetFileSize(void) {
  uint32_t handle = ARG(0);
  uint32_t high_va = ARG(1);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL || h->type != K32_HANDLE_FILE || h->fd < 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = K32_INVALID_FILE_SIZE;
    return;
  }
  struct stat st;
  if (fstat(h->fd, &st) != 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = K32_INVALID_FILE_SIZE;
    return;
  }
  uint64_t size = (uint64_t)st.st_size;
  if (high_va == 0 && size > 0xFFFFFFFFull) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_FILE_SIZE;
    return;
  }
  if (high_va != 0) sab_wr32(high_va, (uint32_t)(size >> 32));
  k32_set_last_error(ERROR_SUCCESS);
  g_eax = (uint32_t)size;
}

void k32_GetFileInformationByHandle(void) {
  uint32_t handle = ARG(0);
  uint32_t info_va = ARG(1);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL || h->type != K32_HANDLE_FILE || h->fd < 0 || info_va == 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  struct stat st;
  if (fstat(h->fd, &st) != 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  memset(SAB_G2H(info_va), 0, 52);
  sab_wr32(info_va + 0, attributes_from_stat(&st));
  struct k32_filetime ft;
  filetime_from_unix(&ft, st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
  sab_wr32(info_va + 4, ft.low);
  sab_wr32(info_va + 8, ft.high);
  sab_wr32(info_va + 12, ft.low);
  sab_wr32(info_va + 16, ft.high);
  sab_wr32(info_va + 20, ft.low);
  sab_wr32(info_va + 24, ft.high);
  sab_wr32(info_va + 28, 0x5A5A5A5Au);
  uint64_t size = (uint64_t)st.st_size;
  sab_wr32(info_va + 32, (uint32_t)(size >> 32));
  sab_wr32(info_va + 36, (uint32_t)size);
  sab_wr32(info_va + 40, (uint32_t)st.st_nlink);
  sab_wr32(info_va + 44, (uint32_t)((uint64_t)st.st_ino >> 32));
  sab_wr32(info_va + 48, (uint32_t)st.st_ino);
  g_eax = 1;
}

void k32_FileTimeToDosDateTime(void) {
  uint32_t ft_va = ARG(0);
  uint32_t date_va = ARG(1);
  uint32_t time_va = ARG(2);
  if (ft_va == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint64_t ft = ((uint64_t)sab_rd32(ft_va + 4) << 32) | sab_rd32(ft_va);
  int64_t sec = (int64_t)(ft / 10000000ull) - 11644473600LL;
  time_t t = (time_t)sec;
  struct tm tm;
  if (gmtime_r(&t, &tm) == NULL) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  int year = tm.tm_year + 1900;
  if (year < 1980 || year > 2107) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint16_t dos_date = (uint16_t)(((year - 1980) << 9) | ((tm.tm_mon + 1) << 5) |
                                 tm.tm_mday);
  uint16_t dos_time = (uint16_t)((tm.tm_hour << 11) | (tm.tm_min << 5) |
                                 (tm.tm_sec / 2));
  if (date_va != 0) sab_wr16(date_va, dos_date);
  if (time_va != 0) sab_wr16(time_va, dos_time);
  g_eax = 1;
}

void k32_FlushFileBuffers(void) {
  uint32_t handle = ARG(0);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (h->type == K32_HANDLE_CONSOLE) {
    if (h->aux == 1) fflush(stdout);
    if (h->aux == 2) fflush(stderr);
    g_eax = 1;
    return;
  }
  if (h->type == K32_HANDLE_FILE && h->fd >= 0) {
    if (fsync(h->fd) != 0 && errno != EINVAL && errno != EROFS) {
      k32_set_last_error(ERROR_WRITE_FAULT);
      g_eax = 0;
      return;
    }
    g_eax = 1;
    return;
  }
  if (h->type == K32_HANDLE_MAPPING) {
    g_eax = 1;
    return;
  }
  k32_set_last_error(ERROR_INVALID_HANDLE);
  g_eax = 0;
}

void k32_SetEndOfFile(void) {
  uint32_t handle = ARG(0);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL || h->type != K32_HANDLE_FILE || h->fd < 0) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (ftruncate(h->fd, (off_t)h->pos) != 0) {
    k32_set_last_error(errno_win32(errno));
    g_eax = 0;
    return;
  }
  g_eax = 1;
}

void k32_GetFileAttributesA(void) {
  char guest[1024];
  char host[4096];
  if (!read_guest_path(ARG(0), guest, sizeof(guest))) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_FILE_ATTRIBUTES;
    return;
  }
  uint32_t err = k32_path_map(guest, false, host, sizeof(host), NULL, 0);
  if (err != ERROR_SUCCESS) {
    k32_set_last_error(err);
    g_eax = K32_INVALID_FILE_ATTRIBUTES;
    return;
  }
  struct stat st;
  if (lstat(host, &st) != 0) {
    k32_set_last_error(errno_win32(errno));
    g_eax = K32_INVALID_FILE_ATTRIBUTES;
    return;
  }
  g_eax = attributes_from_stat(&st);
}

void k32_CreateDirectoryA(void) {
  char guest[1024];
  char host[4096];
  if (!read_guest_path(ARG(0), guest, sizeof(guest))) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t err = k32_path_map(guest, true, host, sizeof(host), NULL, 0);
  if (err != ERROR_SUCCESS) {
    k32_set_last_error(err);
    g_eax = 0;
    return;
  }
  if (mkdir(host, 0777) != 0) {
    k32_set_last_error(errno == EEXIST ? ERROR_ALREADY_EXISTS : errno_win32(errno));
    g_eax = 0;
    return;
  }
  g_eax = 1;
}

void k32_GetCurrentDirectoryA(void) {
  uint32_t cap = ARG(0);
  uint32_t buffer = ARG(1);
  const char* cwd = k32_guest_cwd();
  uint32_t len = (uint32_t)strlen(cwd);
  if (cap <= len) {
    k32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
    g_eax = len + 1;
    return;
  }
  if (buffer == 0) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  k32_copy_to_guest(buffer, cwd, cap);
  g_eax = len;
}

void k32_SetCurrentDirectoryA(void) {
  char guest[1024];
  char host[4096];
  char rel[1024];
  if (!read_guest_path(ARG(0), guest, sizeof(guest))) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t err = k32_path_map(guest, false, host, sizeof(host), rel, sizeof(rel));
  if (err != ERROR_SUCCESS) {
    k32_set_last_error(err);
    g_eax = 0;
    return;
  }
  struct stat st;
  if (lstat(host, &st) != 0) {
    k32_set_last_error(errno_win32(errno));
    g_eax = 0;
    return;
  }
  if (!S_ISDIR(st.st_mode)) {
    k32_set_last_error(ERROR_DIRECTORY);
    g_eax = 0;
    return;
  }
  k32_set_guest_cwd_relative(rel);
  g_eax = 1;
}

/* ── Directory enumeration ────────────────────────────────────────────── */
void k32_FindFirstFileA(void) {
  char pattern[1024];
  if (!read_guest_path(ARG(0), pattern, sizeof(pattern))) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  size_t len = strlen(pattern);
  if (len == 0 || pattern[len - 1] == '\\') {
    k32_set_last_error(ERROR_INVALID_NAME);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  char dir_guest[1024];
  const char* leaf;
  char* slash = strrchr(pattern, '\\');
  if (slash == NULL) {
    snprintf(dir_guest, sizeof(dir_guest), "%s", k32_guest_cwd());
    leaf = pattern;
  } else {
    size_t dlen = (size_t)(slash - pattern);
    if (dlen == 0) {
      snprintf(dir_guest, sizeof(dir_guest), "\\");
    } else if (dlen == 2 && pattern[1] == ':') {
      dir_guest[0] = pattern[0];
      dir_guest[1] = ':';
      dir_guest[2] = '\0';
    } else {
      if (dlen >= sizeof(dir_guest)) {
        k32_set_last_error(ERROR_FILENAME_EXCED_RANGE);
        g_eax = K32_INVALID_HANDLE_VALUE;
        return;
      }
      memcpy(dir_guest, pattern, dlen);
      dir_guest[dlen] = '\0';
    }
    leaf = slash + 1;
  }

  char host_dir[4096];
  uint32_t err = k32_path_map(dir_guest, false, host_dir, sizeof(host_dir), NULL, 0);
  if (err != ERROR_SUCCESS) {
    k32_set_last_error(err);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  struct stat dst;
  if (lstat(host_dir, &dst) != 0 || !S_ISDIR(dst.st_mode)) {
    k32_set_last_error(ERROR_PATH_NOT_FOUND);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }

  DIR* dir = opendir(host_dir);
  if (dir == NULL) {
    k32_set_last_error(errno_win32(errno));
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  bool wildcard = strchr(leaf, '*') != NULL || strchr(leaf, '?') != NULL;
  char matched[K32_MAX_PATH];
  struct stat matched_st;
  bool found = false;
  struct dirent* ent;
  while ((ent = readdir(dir)) != NULL) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
    bool ok = wildcard ? k32_wildcard_match(leaf, ent->d_name)
                       : k32_stricmp(leaf, ent->d_name) == 0;
    if (!ok) continue;
    char full[4096];
    int n = snprintf(full, sizeof(full), "%s/%s", host_dir, ent->d_name);
    if (n < 0 || (size_t)n >= sizeof(full)) continue;
    struct stat st;
    if (lstat(full, &st) != 0) continue;
    snprintf(matched, sizeof(matched), "%s", ent->d_name);
    matched_st = st;
    found = true;
    break;
  }
  closedir(dir);
  if (!found) {
    k32_set_last_error(ERROR_FILE_NOT_FOUND);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  uint32_t handle = k32_handle_new(K32_HANDLE_FIND);
  if (handle == 0) {
    k32_set_last_error(ERROR_TOO_MANY_OPEN_FILES);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  write_find_data(matched, &matched_st, ARG(1));
  g_eax = handle;
}

void k32_FindClose(void) {
  uint32_t handle = ARG(0);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL || h->type != K32_HANDLE_FIND) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  k32_handle_close(handle);
  g_eax = 1;
}

/* ── Memory-mapped files ──────────────────────────────────────────────── */
static bool protect_writable(uint32_t protect) {
  return protect == PAGE_READWRITE || protect == PAGE_WRITECOPY ||
         protect == PAGE_EXECUTE_READWRITE;
}

void k32_CreateFileMappingA(void) {
  uint32_t file_handle = ARG(0);
  uint32_t protect = ARG(2);
  uint32_t max_high = ARG(3);
  uint32_t max_low = ARG(4);
  uint32_t name_va = ARG(5);
  if (name_va != 0) {
    /* Single-process runtime: named mappings work, but are not shared with
     * another CreateFileMappingA call using the same name. */
    sab_unimplemented("CreateFileMappingA(named mapping sharing)");
  }
  if (protect != PAGE_READONLY && protect != PAGE_READWRITE &&
      protect != PAGE_WRITECOPY && protect != PAGE_EXECUTE_READ &&
      protect != PAGE_EXECUTE_READWRITE) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  int fd = -1;
  uint64_t size = ((uint64_t)max_high << 32) | max_low;
  if (file_handle == K32_INVALID_HANDLE_VALUE) {
    if (size == 0) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = 0;
      return;
    }
  } else {
    struct k32_handle* h = k32_handle_lookup(file_handle);
    if (h == NULL || h->type != K32_HANDLE_FILE || h->fd < 0) {
      k32_set_last_error(ERROR_INVALID_HANDLE);
      g_eax = 0;
      return;
    }
    if (protect_writable(protect) && !h->writable) {
      k32_set_last_error(ERROR_ACCESS_DENIED);
      g_eax = 0;
      return;
    }
    if (!h->readable) {
      k32_set_last_error(ERROR_ACCESS_DENIED);
      g_eax = 0;
      return;
    }
    struct stat st;
    if (fstat(h->fd, &st) != 0) {
      k32_set_last_error(ERROR_INVALID_HANDLE);
      g_eax = 0;
      return;
    }
    if (size == 0) size = (uint64_t)st.st_size;
    if (size == 0) {
      k32_set_last_error(ERROR_INVALID_PARAMETER);
      g_eax = 0;
      return;
    }
    fd = dup(h->fd);
    if (fd < 0) {
      k32_set_last_error(errno_win32(errno));
      g_eax = 0;
      return;
    }
  }

  uint32_t slot = MAX_MAPPINGS;
  for (uint32_t i = 0; i < MAX_MAPPINGS; ++i) {
    if (!g_mappings[i].used) {
      slot = i;
      break;
    }
  }
  if (slot == MAX_MAPPINGS) {
    if (fd >= 0) close(fd);
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  g_mappings[slot].used = true;
  g_mappings[slot].fd = fd;
  g_mappings[slot].size = size;
  g_mappings[slot].protect = protect;

  uint32_t handle = k32_handle_new(K32_HANDLE_MAPPING);
  if (handle == 0) {
    if (fd >= 0) close(fd);
    g_mappings[slot].used = false;
    k32_set_last_error(ERROR_TOO_MANY_OPEN_FILES);
    g_eax = 0;
    return;
  }
  k32_handle_lookup(handle)->aux = slot;
  g_eax = handle;
}

void k32_MapViewOfFile(void) {
  uint32_t handle = ARG(0);
  uint32_t access = ARG(1);
  uint64_t offset = ((uint64_t)ARG(2) << 32) | ARG(3);
  uint64_t bytes = ARG(4);
  struct k32_handle* h = k32_handle_lookup(handle);
  if (h == NULL || h->type != K32_HANDLE_MAPPING) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  struct mapping* m = mapping_at(h->aux);
  if (m == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (offset >= m->size) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (bytes == 0) bytes = m->size - offset;
  if (bytes > m->size - offset) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (bytes > (uint64_t)(VIEW_LIMIT - VIEW_BASE)) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  bool writable = (access & (FILE_MAP_WRITE | FILE_MAP_COPY | FILE_MAP_ALL_ACCESS)) != 0 &&
                  protect_writable(m->protect);
  int view_fd = -1;
  if (m->fd >= 0) {
    view_fd = dup(m->fd);
    if (view_fd < 0) {
      k32_set_last_error(errno_win32(errno));
      g_eax = 0;
      return;
    }
  }
  uint32_t base = view_alloc((uint32_t)bytes);
  if (base == 0) {
    if (view_fd >= 0) close(view_fd);
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  if (view_fd < 0) {
    memset(SAB_G2H(base), 0, (size_t)bytes);
  } else {
    uint64_t done = 0;
    while (done < bytes) {
      ssize_t n = pread(view_fd, (uint8_t*)SAB_G2H(base) + done, (size_t)(bytes - done),
                        (off_t)(offset + done));
      if (n < 0) {
        if (errno == EINTR) continue;
        close(view_fd);
        view_free(base, (uint32_t)bytes);
        k32_set_last_error(ERROR_READ_FAULT);
        g_eax = 0;
        return;
      }
      if (n == 0) break;
      done += (uint64_t)n;
    }
    if (done < bytes) {
      memset((uint8_t*)SAB_G2H(base) + done, 0, (size_t)(bytes - done));
    }
  }
  for (int i = 0; i < MAX_VIEWS; ++i) {
    if (g_views[i].used) continue;
    g_views[i].used = true;
    g_views[i].base = base;
    g_views[i].size = (uint32_t)bytes;
    g_views[i].fd = view_fd;
    g_views[i].offset = offset;
    g_views[i].writable = writable;
    g_eax = base;
    return;
  }
  if (view_fd >= 0) close(view_fd);
  view_free(base, (uint32_t)bytes);
  k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
  g_eax = 0;
}

void k32_UnmapViewOfFile(void) {
  uint32_t va = ARG(0);
  struct view* v = view_find(va);
  if (v == NULL) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (v->writable && v->fd >= 0) {
    uint64_t done = 0;
    while (done < v->size) {
      ssize_t n = pwrite(v->fd, (const uint8_t*)SAB_G2H(v->base) + done,
                         (size_t)(v->size - done), (off_t)(v->offset + done));
      if (n < 0) {
        if (errno == EINTR) continue;
        k32_set_last_error(ERROR_WRITE_FAULT);
        g_eax = 0;
        return;
      }
      done += (uint64_t)n;
    }
  }
  uint32_t base = v->base;
  uint32_t size = v->size;
  if (v->fd >= 0) close(v->fd);
  v->used = false;
  v->fd = -1;
  view_free(base, size);
  g_eax = 1;
}

/* ── Drives ───────────────────────────────────────────────────────────── */
void k32_GetLogicalDrives(void) {
  g_eax = (1u << 2) | (1u << 3); /* C: and D: */
}

static char drive_of(const char* path) {
  if (path == NULL) return 0;
  if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
      path[1] == ':') {
    return (char)toupper((unsigned char)path[0]);
  }
  return 0;
}

void k32_GetDriveTypeA(void) {
  char drive = drive_of((const char*)SAB_PTR(ARG(0)));
  if (drive == 'C') {
    g_eax = DRIVE_FIXED;
  } else if (drive == 'D') {
    g_eax = DRIVE_CDROM;
  } else {
    g_eax = DRIVE_NO_ROOT_DIR;
  }
}

void k32_GetVolumeInformationA(void) {
  uint32_t root_va = ARG(0);
  uint32_t label_va = ARG(1);
  uint32_t label_size = ARG(2);
  uint32_t serial_va = ARG(3);
  uint32_t max_component_va = ARG(4);
  uint32_t flags_va = ARG(5);
  uint32_t fs_name_va = ARG(6);
  uint32_t fs_name_size = ARG(7);
  char drive = drive_of((const char*)SAB_PTR(root_va));
  if (drive != 'C' && drive != 'D') {
    k32_set_last_error(ERROR_NOT_READY);
    g_eax = 0;
    return;
  }
  static const char label[] = "SecretAgent";
  static const char fs_name[] = "FAT32";
  if (label_va != 0 && label_size > 0) {
    uint32_t n = (uint32_t)strlen(label);
    if (n > label_size - 1) n = label_size - 1;
    memcpy(SAB_G2H(label_va), label, n);
    sab_wr8(label_va + n, 0);
  }
  if (serial_va != 0) sab_wr32(serial_va, 0x5A5A5A5Au);
  if (max_component_va != 0) sab_wr32(max_component_va, 255);
  if (flags_va != 0) {
    sab_wr32(flags_va, FILE_CASE_SENSITIVE_SEARCH | FILE_CASE_PRESERVED_NAMES);
  }
  if (fs_name_va != 0 && fs_name_size > 0) {
    uint32_t n = (uint32_t)strlen(fs_name);
    if (n > fs_name_size - 1) n = fs_name_size - 1;
    memcpy(SAB_G2H(fs_name_va), fs_name, n);
    sab_wr8(fs_name_va + n, 0);
  }
  g_eax = 1;
}
