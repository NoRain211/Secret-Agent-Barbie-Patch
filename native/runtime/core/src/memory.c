/* Guest address space: one 4 GiB PROT_NONE reservation, page-granular
 * commits, and the VirtualAlloc reservation tracker. */
#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

pthread_mutex_t g_mem_lock = PTHREAD_MUTEX_INITIALIZER;
uint32_t g_heap_committed_top = SAB_HEAP_BASE;

#define PAGE_SIZE 4096u
#define GUEST_LIMIT SAB_HOST_FN_BASE

struct page_range {
  uint32_t va;
  uint32_t size;
  uint32_t prot;  /* 0 = reserved only */
  uint32_t group; /* one VirtualAlloc reservation, preserved across splits */
};

static struct page_range* g_ranges;
static size_t g_range_count;
static size_t g_range_capacity;
static uint32_t g_next_group = 1;

/* One byte per 4 KiB guest page: bit0 read, bit1 write, bit2 execute.
 * Updated by every mprotect_span(); used by IsBad*Ptr and VirtualQuery. */
#define PAGE_BIT_READ 1u
#define PAGE_BIT_WRITE 2u
#define PAGE_BIT_EXEC 4u
static uint8_t* g_page_access;

static uint32_t align_down(uint32_t value, uint32_t align) {
  return value & ~(align - 1u);
}

static bool align_up(uint32_t value, uint32_t align, uint32_t* out) {
  uint64_t v = ((uint64_t)value + align - 1u) & ~((uint64_t)align - 1u);
  if (v > UINT32_MAX) return false;
  *out = (uint32_t)v;
  return true;
}

/* Rounds [va, va+size) out to whole pages. */
static bool page_span(uint32_t va, uint32_t size, uint32_t* out_va,
                      uint32_t* out_size) {
  if (size == 0 || va == 0) return false;
  uint64_t start = (uint64_t)va & ~((uint64_t)PAGE_SIZE - 1u);
  uint64_t end = ((uint64_t)va + size + PAGE_SIZE - 1u) & ~((uint64_t)PAGE_SIZE - 1u);
  if (start < SAB_NULL_GUARD_END) return false;
  if (end > GUEST_LIMIT || end <= start) return false;
  *out_va = (uint32_t)start;
  *out_size = (uint32_t)(end - start);
  return true;
}

static int host_prot(uint32_t page_prot) {
  int p = 0;
  if (page_prot & SAB_PAGE_EXECUTE) p |= PROT_EXEC;
  if (page_prot & (SAB_PAGE_READONLY | SAB_PAGE_READWRITE | SAB_PAGE_WRITECOPY |
                   SAB_PAGE_EXECUTE_READ | SAB_PAGE_EXECUTE_READWRITE |
                   SAB_PAGE_EXECUTE_WRITECOPY)) {
    p |= PROT_READ;
  }
  if (page_prot & (SAB_PAGE_READWRITE | SAB_PAGE_WRITECOPY |
                   SAB_PAGE_EXECUTE_READWRITE | SAB_PAGE_EXECUTE_WRITECOPY)) {
    p |= PROT_WRITE;
  }
  if (p == 0) p = PROT_NONE;
  return p;
}

static uint8_t access_bits(uint32_t page_prot) {
  uint8_t bits = 0;
  if (page_prot & (SAB_PAGE_READONLY | SAB_PAGE_READWRITE | SAB_PAGE_WRITECOPY |
                   SAB_PAGE_EXECUTE_READ | SAB_PAGE_EXECUTE_READWRITE |
                   SAB_PAGE_EXECUTE_WRITECOPY)) {
    bits |= PAGE_BIT_READ;
  }
  if (page_prot & (SAB_PAGE_READWRITE | SAB_PAGE_WRITECOPY |
                   SAB_PAGE_EXECUTE_READWRITE | SAB_PAGE_EXECUTE_WRITECOPY)) {
    bits |= PAGE_BIT_WRITE;
  }
  if (page_prot & (SAB_PAGE_EXECUTE | SAB_PAGE_EXECUTE_READ |
                   SAB_PAGE_EXECUTE_READWRITE | SAB_PAGE_EXECUTE_WRITECOPY)) {
    bits |= PAGE_BIT_EXEC;
  }
  return bits;
}

static bool mprotect_span(uint32_t va, uint32_t size, uint32_t page_prot) {
  if (g_mem == NULL) return false;
  if (mprotect(g_mem + va, size, host_prot(page_prot)) != 0) {
    sab_log("memory: mprotect(0x%08x, 0x%x, 0x%x) failed: %s", va, size,
            page_prot, strerror(errno));
    return false;
  }
  if (g_page_access != NULL) {
    memset(g_page_access + (va >> 12), access_bits(page_prot), size >> 12);
  }
  return true;
}

bool sab_core_mem_init(void) {
  if (g_mem != NULL) return true;
#if defined(MAP_NORESERVE)
  const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
#else
  const int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#endif
  void* p = mmap(NULL, (size_t)1u << 32, PROT_NONE, flags, -1, 0);
  if (p == MAP_FAILED) {
    sab_log("memory: cannot reserve 4 GiB guest window: %s", strerror(errno));
    return false;
  }
  g_page_access = calloc(1u << 20, 1);
  if (g_page_access == NULL) {
    munmap(p, (size_t)1u << 32);
    sab_log("memory: cannot allocate the page-access bitmap");
    return false;
  }
  g_mem = (uint8_t*)p;
  return true;
}

bool sab_core_mem_commit(uint32_t va, uint32_t size, uint32_t page_prot) {
  uint32_t start, span;
  if (!page_span(va, size, &start, &span)) return false;
  return mprotect_span(start, span, page_prot);
}

bool sab_core_mem_decommit(uint32_t va, uint32_t size) {
  uint32_t start, span;
  if (!page_span(va, size, &start, &span)) return false;
#ifdef MADV_DONTNEED
  (void)madvise(g_mem + start, span, MADV_DONTNEED);
#endif
  return mprotect_span(start, span, SAB_PAGE_NOACCESS);
}

bool sab_core_mem_protect(uint32_t va, uint32_t size, uint32_t page_prot) {
  uint32_t start, span;
  if (!page_span(va, size, &start, &span)) return false;
  return mprotect_span(start, span, page_prot);
}

bool sab_core_mem_accessible(uint32_t va, uint32_t size, uint32_t page_prot) {
  if (size == 0) return true;
  if (g_mem == NULL || g_page_access == NULL || va < SAB_NULL_GUARD_END) return false;
  uint64_t start = (uint64_t)va & ~((uint64_t)PAGE_SIZE - 1u);
  uint64_t end = ((uint64_t)va + size + PAGE_SIZE - 1u) & ~((uint64_t)PAGE_SIZE - 1u);
  if (end > 0x100000000ull) return false;
  uint8_t required = access_bits(page_prot);
  for (uint64_t page = start; page < end; page += PAGE_SIZE) {
    if ((g_page_access[page >> 12] & required) != required) return false;
  }
  return true;
}

/* ── Page range tracker ─────────────────────────────────────────────────── */

static bool range_overlaps(uint32_t va, uint32_t size) {
  uint64_t end = (uint64_t)va + size;
  for (size_t i = 0; i < g_range_count; ++i) {
    uint64_t rend = (uint64_t)g_ranges[i].va + g_ranges[i].size;
    if (va < rend && g_ranges[i].va < end) return true;
  }
  return false;
}

static uint32_t new_group(void) {
  ++g_next_group;
  if (g_next_group == 0) ++g_next_group;
  return g_next_group;
}

static bool range_add(uint32_t va, uint32_t size, uint32_t prot, uint32_t group) {
  if (g_range_count == g_range_capacity) {
    size_t cap = g_range_capacity ? g_range_capacity * 2 : 32;
    struct page_range* p = realloc(g_ranges, cap * sizeof(*p));
    if (p == NULL) return false;
    g_ranges = p;
    g_range_capacity = cap;
  }
  size_t pos = g_range_count;
  while (pos > 0 && g_ranges[pos - 1].va > va) {
    g_ranges[pos] = g_ranges[pos - 1];
    --pos;
  }
  g_ranges[pos].va = va;
  g_ranges[pos].size = size;
  g_ranges[pos].prot = prot;
  g_ranges[pos].group = group;
  ++g_range_count;
  return true;
}

static void range_remove_at(size_t index) {
  memmove(&g_ranges[index], &g_ranges[index + 1],
          (g_range_count - index - 1) * sizeof(g_ranges[0]));
  --g_range_count;
}

/* Finds a tracked range fully containing [va, va+size). */
static long range_find_containing(uint32_t va, uint32_t size) {
  uint64_t end = (uint64_t)va + size;
  for (size_t i = 0; i < g_range_count; ++i) {
    uint64_t rend = (uint64_t)g_ranges[i].va + g_ranges[i].size;
    if (g_ranges[i].va <= va && end <= rend) return (long)i;
  }
  return -1;
}

/* Splits the range `index` into at most three, giving [va,va+size) `prot`. */
static bool range_split(size_t index, uint32_t va, uint32_t size, uint32_t prot) {
  struct page_range r = g_ranges[index];
  uint64_t end = (uint64_t)va + size;
  uint64_t rend = (uint64_t)r.va + r.size;
  range_remove_at(index);
  if (r.va < va) {
    if (!range_add(r.va, va - r.va, r.prot, r.group)) return false;
  }
  if (!range_add(va, size, prot, r.group)) return false;
  if (end < rend) {
    if (!range_add((uint32_t)end, (uint32_t)(rend - end), r.prot, r.group)) return false;
  }
  return true;
}

/* Merges adjacent ranges with equal protection (cosmetic, keeps the list
 * small over a long run). */
static void range_merge(void) {
  size_t i = 0;
  while (i + 1 < g_range_count) {
    uint64_t end = (uint64_t)g_ranges[i].va + g_ranges[i].size;
    if (end == g_ranges[i + 1].va && g_ranges[i].prot == g_ranges[i + 1].prot &&
        g_ranges[i].group == g_ranges[i + 1].group) {
      g_ranges[i].size += g_ranges[i + 1].size;
      range_remove_at(i + 1);
    } else {
      ++i;
    }
  }
}

static bool conflicts_with_fixed(uint32_t va, uint32_t size) {
  uint64_t end = (uint64_t)va + size;
  struct {
    uint32_t va, size;
  } const wedges[] = {
      {0, SAB_NULL_GUARD_END},
      {SAB_TEB_VA, 0x2000}, /* TEB + PEB */
      {SAB_STACK_BASE, SAB_STACK_TOP - SAB_STACK_BASE},
      {SAB_HEAP_BASE, g_heap_committed_top - SAB_HEAP_BASE},
  };
  for (size_t i = 0; i < sizeof(wedges) / sizeof(wedges[0]); ++i) {
    uint64_t wend = (uint64_t)wedges[i].va + wedges[i].size;
    if (wedges[i].size != 0 && va < wend && wedges[i].va < end) return true;
  }
  /* The whole heap range belongs to the growing sab_guest_alloc arena, not
   * just the part committed so far.  A fixed VirtualAlloc there could be
   * overwritten when the heap grows; fail it so kernel32 can fall back. */
  if (va < SAB_HEAP_LIMIT && SAB_HEAP_BASE < end) return true;
  uint32_t image = sab_core_image_base();
  uint32_t image_size = sab_core_image_size();
  if (image_size != 0 && va < (uint64_t)image + image_size && image < end) {
    return true;
  }
  return false;
}

uint32_t sab_core_pages_alloc(uint32_t hint_va, uint32_t size, uint32_t page_prot) {
  if (size == 0) return 0;
  uint32_t rounded_size;
  if (!align_up(size, PAGE_SIZE, &rounded_size)) return 0;

  pthread_mutex_lock(&g_mem_lock);
  uint32_t result = 0;
  if (hint_va != 0) {
    uint32_t va = align_down(hint_va, PAGE_SIZE);
    uint64_t end = (uint64_t)va + rounded_size;
    if (va >= SAB_NULL_GUARD_END && end <= GUEST_LIMIT &&
        !range_overlaps(va, rounded_size) && !conflicts_with_fixed(va, rounded_size)) {
      uint32_t group = new_group();
      if (range_add(va, rounded_size, page_prot, group) &&
          mprotect_span(va, rounded_size, page_prot)) {
        result = va;
      } else {
        for (size_t i = 0; i < g_range_count; ++i) {
          if (g_ranges[i].group == group) {
            range_remove_at(i);
            break;
          }
        }
      }
    }
  } else if (rounded_size <= SAB_PAGE_ARENA_END - SAB_PAGE_ARENA_BASE) {
    uint32_t candidate = align_down(SAB_PAGE_ARENA_END - rounded_size, PAGE_SIZE);
    while (candidate >= SAB_PAGE_ARENA_BASE) {
      if (!range_overlaps(candidate, rounded_size) &&
          !conflicts_with_fixed(candidate, rounded_size)) {
        break;
      }
      if (candidate < SAB_PAGE_ARENA_BASE + PAGE_SIZE) break;
      candidate -= PAGE_SIZE;
    }
    if (candidate >= SAB_PAGE_ARENA_BASE) {
      uint32_t group = new_group();
      if (range_add(candidate, rounded_size, page_prot, group) &&
          mprotect_span(candidate, rounded_size, page_prot)) {
        result = candidate;
      } else {
        for (size_t i = 0; i < g_range_count; ++i) {
          if (g_ranges[i].group == group) {
            range_remove_at(i);
            break;
          }
        }
      }
    }
  }
  if (result == 0) {
    sab_log("memory: page alloc failed (hint 0x%08x, size 0x%x)", hint_va, size);
  }
  pthread_mutex_unlock(&g_mem_lock);
  return result;
}

uint32_t sab_core_pages_reserve(uint32_t hint_va, uint32_t size) {
  if (size == 0) return 0;
  uint32_t rounded_size;
  if (!align_up(size, PAGE_SIZE, &rounded_size)) return 0;
  pthread_mutex_lock(&g_mem_lock);
  uint32_t result = 0;
  if (hint_va != 0) {
    uint32_t va = align_down(hint_va, PAGE_SIZE);
    uint64_t end = (uint64_t)va + rounded_size;
    if (va >= SAB_NULL_GUARD_END && end <= GUEST_LIMIT &&
        !range_overlaps(va, rounded_size) && !conflicts_with_fixed(va, rounded_size) &&
        range_add(va, rounded_size, 0, new_group())) {
      result = va;
    }
  } else if (rounded_size <= SAB_PAGE_ARENA_END - SAB_PAGE_ARENA_BASE) {
    uint32_t candidate = align_down(SAB_PAGE_ARENA_END - rounded_size, PAGE_SIZE);
    while (candidate >= SAB_PAGE_ARENA_BASE) {
      if (!range_overlaps(candidate, rounded_size) &&
          !conflicts_with_fixed(candidate, rounded_size)) {
        break;
      }
      if (candidate < SAB_PAGE_ARENA_BASE + PAGE_SIZE) break;
      candidate -= PAGE_SIZE;
    }
    if (candidate >= SAB_PAGE_ARENA_BASE &&
        range_add(candidate, rounded_size, 0, new_group())) {
      result = candidate;
    }
  }
  pthread_mutex_unlock(&g_mem_lock);
  return result;
}

bool sab_core_pages_commit(uint32_t va, uint32_t size, uint32_t page_prot) {
  if (va == 0 || size == 0) return false;
  uint32_t start, span;
  if (!page_span(va, size, &start, &span)) return false;
  pthread_mutex_lock(&g_mem_lock);
  bool ok = false;
  long index = range_find_containing(start, span);
  if (index >= 0) {
    ok = range_split((size_t)index, start, span, page_prot) &&
         mprotect_span(start, span, page_prot);
    range_merge();
  } else if (!range_overlaps(start, span) && !conflicts_with_fixed(start, span) &&
             start >= SAB_NULL_GUARD_END) {
    ok = range_add(start, span, page_prot, new_group()) &&
         mprotect_span(start, span, page_prot);
  }
  pthread_mutex_unlock(&g_mem_lock);
  return ok;
}

bool sab_core_pages_decommit(uint32_t va, uint32_t size) {
  if (va == 0 || size == 0) return false;
  uint32_t start, span;
  if (!page_span(va, size, &start, &span)) return false;
  pthread_mutex_lock(&g_mem_lock);
  long index = range_find_containing(start, span);
  if (index >= 0) {
    (void)range_split((size_t)index, start, span, 0);
    range_merge();
  }
#ifdef MADV_DONTNEED
  (void)madvise(g_mem + start, span, MADV_DONTNEED);
#endif
  bool ok = mprotect_span(start, span, SAB_PAGE_NOACCESS);
  pthread_mutex_unlock(&g_mem_lock);
  return ok;
}

bool sab_core_pages_free(uint32_t va, uint32_t size) {
  if (va == 0) return false;
  uint32_t start = align_down(va, PAGE_SIZE);
  uint32_t span;
  if (size == 0) {
    pthread_mutex_lock(&g_mem_lock);
    bool found = false;
    uint32_t group = 0;
    for (size_t i = 0; i < g_range_count; ++i) {
      if (g_ranges[i].va == start) {
        group = g_ranges[i].group;
        found = true;
        break;
      }
    }
    if (found) {
      size_t i = 0;
      while (i < g_range_count) {
        if (g_ranges[i].group == group) {
          uint32_t rva = g_ranges[i].va;
          uint32_t rsize = g_ranges[i].size;
          range_remove_at(i);
#ifdef MADV_DONTNEED
          (void)madvise(g_mem + rva, rsize, MADV_DONTNEED);
#endif
          (void)mprotect_span(rva, rsize, SAB_PAGE_NOACCESS);
        } else {
          ++i;
        }
      }
    }
    pthread_mutex_unlock(&g_mem_lock);
    return found;
  }
  if (!page_span(va, size, &start, &span)) return false;
  pthread_mutex_lock(&g_mem_lock);
  long index = range_find_containing(start, span);
  bool ok = false;
  if (index >= 0) {
    if (g_ranges[index].va == start && g_ranges[index].size == span) {
      range_remove_at((size_t)index);
      ok = true;
    } else {
      ok = range_split((size_t)index, start, span, 0);
      if (ok) {
        for (size_t i = 0; i < g_range_count; ++i) {
          if (g_ranges[i].va == start && g_ranges[i].size == span) {
            range_remove_at(i);
            break;
          }
        }
      }
    }
  }
  if (ok) {
#ifdef MADV_DONTNEED
    (void)madvise(g_mem + start, span, MADV_DONTNEED);
#endif
    (void)mprotect_span(start, span, SAB_PAGE_NOACCESS);
  }
  pthread_mutex_unlock(&g_mem_lock);
  return ok;
}

/* ── kernel32 page interface ───────────────────────────────────────────────
 * runtime/kernel32 reaches these through weak references (see its
 * CONTRACT_REQUESTS.md) so its unit tests still run on the fake core. They
 * map kernel32's reserve/commit model onto the page tracker above. */
uint32_t sab_guest_reserve(uint32_t size, uint32_t hint) {
  return sab_core_pages_reserve(hint, size);
}

bool sab_guest_commit(uint32_t va, uint32_t size) {
  return sab_core_pages_commit(va, size, SAB_PAGE_READWRITE);
}

bool sab_guest_decommit(uint32_t va, uint32_t size) {
  if (size != 0) return sab_core_pages_decommit(va, size);
  /* size 0: from va to the end of its reservation (VirtualFree semantics). */
  uint32_t start = align_down(va, PAGE_SIZE);
  pthread_mutex_lock(&g_mem_lock);
  uint32_t group = 0, end = 0;
  bool found = false;
  for (size_t i = 0; i < g_range_count; ++i) {
    if (start >= g_ranges[i].va && start < g_ranges[i].va + g_ranges[i].size) {
      group = g_ranges[i].group;
      found = true;
      break;
    }
  }
  for (size_t i = 0; found && i < g_range_count; ++i) {
    if (g_ranges[i].group == group && g_ranges[i].va + g_ranges[i].size > end) {
      end = g_ranges[i].va + g_ranges[i].size;
    }
  }
  pthread_mutex_unlock(&g_mem_lock);
  return found && end > start && sab_core_pages_decommit(start, end - start);
}

bool sab_guest_release(uint32_t va) { return sab_core_pages_free(va, 0); }

bool sab_guest_is_committed(uint32_t va, uint32_t size) {
  return sab_core_mem_accessible(va, size ? size : 1, SAB_PAGE_READONLY);
}
