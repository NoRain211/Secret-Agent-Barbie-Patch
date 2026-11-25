/* Heap* and Virtual* memory APIs, plus the IsBad* probes.
 *
 * Heap allocations are carved out of guest memory chunks obtained from
 * sab_guest_alloc. Each block carries a 16-byte header, giving 16-byte
 * aligned user data, like the x86 Windows heap's 8-byte alignment (more is
 * harmless for this CRT).
 *
 * VirtualAlloc reserves and commits page-granular guest address space. Real
 * core will provide page-level helpers; when they are not linked (unit tests
 * with sab_fake_core, or an older core) a local bookkeeping implementation
 * takes over. The declarations we expect from core are listed in
 * CONTRACT_REQUESTS.md.
 */
#include "internal.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ── Optional core page helpers (weak so tests link without them) ──────── */
extern uint32_t sab_guest_reserve(uint32_t size, uint32_t hint) __attribute__((weak));
extern bool sab_guest_commit(uint32_t va, uint32_t size) __attribute__((weak));
extern bool sab_guest_decommit(uint32_t va, uint32_t size) __attribute__((weak));
extern bool sab_guest_release(uint32_t va) __attribute__((weak));
extern bool sab_guest_is_committed(uint32_t va, uint32_t size) __attribute__((weak));

#define HEAP_MAGIC 0x4833324Bu /* "K32H" */
#define BLOCK_HEADER 16u
#define BLOCK_FLAG_FREE 1u
#define MAX_HEAPS 32
#define HEAP_HANDLE_BASE 0x0000A000u

struct heap_block {
  uint32_t magic;
  uint32_t size;  /* usable bytes following the header, 16-byte multiple */
  uint32_t flags; /* BLOCK_FLAG_FREE or 0 */
  uint32_t next;  /* guest VA of the next header, 0 at the end */
};

struct heap {
  bool used;
  uint32_t first;
  uint32_t last;
};

static struct heap g_heaps[MAX_HEAPS];
static bool g_default_heap_created;
static uint32_t g_default_heap;

static struct heap* heap_from_handle(uint32_t handle) {
  if (handle == 0) {
    if (!g_default_heap_created) {
      g_default_heap_created = true;
      g_default_heap = 0;
      /* HeapCreate via the exported bridge would set g_eax; do it directly. */
      for (int i = 0; i < MAX_HEAPS; ++i) {
        if (!g_heaps[i].used) {
          g_heaps[i].used = true;
          g_default_heap = HEAP_HANDLE_BASE + (uint32_t)i * 4u;
          break;
        }
      }
    }
    handle = g_default_heap;
  }
  if (handle < HEAP_HANDLE_BASE) return NULL;
  uint32_t idx = (handle - HEAP_HANDLE_BASE) / 4u;
  if ((handle - HEAP_HANDLE_BASE) % 4u != 0 || idx >= MAX_HEAPS) return NULL;
  if (!g_heaps[idx].used) return NULL;
  return &g_heaps[idx];
}

static struct heap_block* block_at(uint32_t va) {
  if (va == 0) return NULL;
  return (struct heap_block*)SAB_G2H(va);
}

static uint32_t align_up(uint32_t v, uint32_t a) {
  return (v + a - 1u) & ~(a - 1u);
}

/* Blocks are listed in allocation order across all chunks, so list
 * neighbours are not necessarily memory neighbours: the last block of one
 * chunk is followed by the first block of the next, with other guest memory
 * in between. Only physically contiguous blocks may merge. */
static bool blocks_adjacent(uint32_t va, const struct heap_block* b, uint32_t next_va) {
  return (uint64_t)va + BLOCK_HEADER + b->size == next_va;
}

static void heap_coalesce(struct heap* h) {
  uint32_t cur = h->first;
  uint32_t prev = 0;
  while (cur != 0) {
    struct heap_block* b = block_at(cur);
    if (b->magic != HEAP_MAGIC) {
      /* Corrupt list: stop rather than walking random memory. */
      if (prev != 0) block_at(prev)->next = 0;
      h->last = prev;
      return;
    }
    if (prev != 0) {
      struct heap_block* p = block_at(prev);
      if ((p->flags & BLOCK_FLAG_FREE) && (b->flags & BLOCK_FLAG_FREE) &&
          blocks_adjacent(prev, p, cur)) {
        p->size += BLOCK_HEADER + b->size;
        p->next = b->next;
        if (h->last == cur) h->last = prev;
        cur = p->next;
        continue;
      }
    }
    prev = cur;
    cur = b->next;
  }
}

static bool heap_add_chunk(struct heap* h, uint32_t min_size) {
  uint64_t want = (uint64_t)min_size + BLOCK_HEADER + 65536u;
  if (want < 65536u) want = 65536u;
  if (want > 0x20000000u) return false;
  uint32_t chunk = sab_guest_alloc((uint32_t)want, 16);
  if (chunk == 0) return false;
  struct heap_block* b = block_at(chunk);
  b->magic = HEAP_MAGIC;
  b->size = (uint32_t)(want - BLOCK_HEADER);
  b->flags = BLOCK_FLAG_FREE;
  b->next = 0;
  if (h->last != 0) {
    block_at(h->last)->next = chunk;
  } else {
    h->first = chunk;
  }
  h->last = chunk;
  return true;
}

static uint32_t heap_alloc_impl(struct heap* h, uint32_t flags, uint32_t size) {
  if (size > 0x20000000u) return 0;
  uint32_t need = align_up(size ? size : 1u, 16u);
  if (need < size) return 0;
  uint32_t cur = h->first;
  while (cur != 0) {
    struct heap_block* b = block_at(cur);
    if (b->magic != HEAP_MAGIC) break;
    if ((b->flags & BLOCK_FLAG_FREE) && b->size >= need) break;
    cur = b->next;
  }
  if (cur == 0) {
    if (!heap_add_chunk(h, need)) return 0;
    cur = h->last;
  }
  struct heap_block* b = block_at(cur);
  if (b->size >= need + BLOCK_HEADER + 16u) {
    uint32_t rest_va = cur + BLOCK_HEADER + need;
    struct heap_block* rest = block_at(rest_va);
    rest->magic = HEAP_MAGIC;
    rest->size = b->size - need - BLOCK_HEADER;
    rest->flags = BLOCK_FLAG_FREE;
    rest->next = b->next;
    b->size = need;
    b->next = rest_va;
    if (h->last == cur) h->last = rest_va;
  }
  b->flags = 0;
  uint32_t data = cur + BLOCK_HEADER;
  if (flags & HEAP_ZERO_MEMORY) memset(SAB_G2H(data), 0, b->size);
  return data;
}

void k32_HeapCreate(void) {
  uint32_t handle = 0;
  for (int i = 0; i < MAX_HEAPS; ++i) {
    if (!g_heaps[i].used) {
      g_heaps[i].used = true;
      g_heaps[i].first = 0;
      g_heaps[i].last = 0;
      handle = HEAP_HANDLE_BASE + (uint32_t)i * 4u;
      break;
    }
  }
  if (handle == 0) k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
  g_eax = handle;
}

void k32_HeapDestroy(void) {
  struct heap* h = heap_from_handle(ARG(0));
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  h->used = false;
  h->first = 0;
  h->last = 0;
  g_eax = 1;
}

void k32_HeapAlloc(void) {
  struct heap* h = heap_from_handle(ARG(0));
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  uint32_t p = heap_alloc_impl(h, ARG(1), ARG(2));
  if (p == 0) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  g_eax = p;
}

void k32_HeapReAlloc(void) {
  struct heap* h = heap_from_handle(ARG(0));
  uint32_t flags = ARG(1);
  uint32_t ptr = ARG(2);
  uint32_t size = ARG(3);
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (ptr == 0) {
    uint32_t p = heap_alloc_impl(h, flags, size);
    if (p == 0) k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = p;
    return;
  }
  if (size > 0x20000000u) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  struct heap_block* b = block_at(ptr - BLOCK_HEADER);
  if (ptr < BLOCK_HEADER || b->magic != HEAP_MAGIC || (b->flags & BLOCK_FLAG_FREE)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  uint32_t need = align_up(size ? size : 1u, 16u);
  uint32_t old_size = b->size;

  if (need <= old_size) {
    if (old_size >= need + BLOCK_HEADER + 16u) {
      uint32_t rest_va = ptr + need;
      struct heap_block* rest = block_at(rest_va);
      rest->magic = HEAP_MAGIC;
      rest->size = old_size - need - BLOCK_HEADER;
      rest->flags = BLOCK_FLAG_FREE;
      rest->next = b->next;
      b->size = need;
      b->next = rest_va;
      if (h->last == ptr - BLOCK_HEADER) h->last = rest_va;
      heap_coalesce(h);
    }
    if ((flags & HEAP_ZERO_MEMORY) && need > old_size) {
      memset(SAB_G2H(ptr + old_size), 0, need - old_size);
    }
    g_eax = ptr;
    return;
  }

  uint32_t next_va = b->next;
  if (next_va != 0) {
    struct heap_block* next = block_at(next_va);
    if (next->magic == HEAP_MAGIC && (next->flags & BLOCK_FLAG_FREE) &&
        blocks_adjacent(ptr - BLOCK_HEADER, b, next_va) &&
        (uint64_t)b->size + BLOCK_HEADER + next->size >= need) {
      b->size += BLOCK_HEADER + next->size;
      b->next = next->next;
      if (h->last == next_va) h->last = ptr - BLOCK_HEADER;
      if (b->size >= need + BLOCK_HEADER + 16u) {
        uint32_t rest_va = ptr + need;
        struct heap_block* rest = block_at(rest_va);
        rest->magic = HEAP_MAGIC;
        rest->size = b->size - need - BLOCK_HEADER;
        rest->flags = BLOCK_FLAG_FREE;
        rest->next = b->next;
        b->size = need;
        b->next = rest_va;
        if (h->last == ptr - BLOCK_HEADER) h->last = rest_va;
        heap_coalesce(h);
      }
      if (flags & HEAP_ZERO_MEMORY) {
        memset(SAB_G2H(ptr + old_size), 0, need - old_size);
      }
      g_eax = ptr;
      return;
    }
  }

  if (flags & HEAP_REALLOC_IN_PLACE_ONLY) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }

  /* Move: allocate uninitialised, copy the old contents, free the old block. */
  uint32_t moved = heap_alloc_impl(h, 0, size);
  if (moved == 0) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  memcpy(SAB_G2H(moved), SAB_G2H(ptr), old_size < need ? old_size : need);
  if ((flags & HEAP_ZERO_MEMORY) && need > old_size) {
    memset(SAB_G2H(moved + old_size), 0, need - old_size);
  }
  b->flags = BLOCK_FLAG_FREE;
  heap_coalesce(h);
  g_eax = moved;
}

void k32_HeapFree(void) {
  struct heap* h = heap_from_handle(ARG(0));
  uint32_t ptr = ARG(2);
  if (h == NULL) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = 0;
    return;
  }
  if (ptr == 0) {
    g_eax = 1;
    return;
  }
  if (ptr < BLOCK_HEADER) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  struct heap_block* b = block_at(ptr - BLOCK_HEADER);
  if (b->magic != HEAP_MAGIC || (b->flags & BLOCK_FLAG_FREE)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  b->flags = BLOCK_FLAG_FREE;
  heap_coalesce(h);
  g_eax = 1;
}

void k32_HeapSize(void) {
  struct heap* h = heap_from_handle(ARG(0));
  uint32_t ptr = ARG(2);
  if (h == NULL || ptr < BLOCK_HEADER) {
    k32_set_last_error(ERROR_INVALID_HANDLE);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  struct heap_block* b = block_at(ptr - BLOCK_HEADER);
  if (b->magic != HEAP_MAGIC || (b->flags & BLOCK_FLAG_FREE)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = K32_INVALID_HANDLE_VALUE;
    return;
  }
  g_eax = b->size;
}

/* ── Virtual memory ────────────────────────────────────────────────────── */
#define VM_BASE 0x02000000u
#define VM_LIMIT 0x40000000u
#define VM_PAGE 0x1000u
#define VM_PAGE_COUNT ((VM_LIMIT - VM_BASE) / VM_PAGE)
#define VM_PAGE_FREE 0u
#define VM_PAGE_RESERVED 1u
#define VM_PAGE_COMMITTED 2u
#define MAX_VM_RESERVATIONS 256

struct vm_reservation {
  bool used;
  uint32_t base;
  uint32_t size;
};

static uint8_t g_vm_state[VM_PAGE_COUNT];
static struct vm_reservation g_vm_reservations[MAX_VM_RESERVATIONS];
static uint32_t g_vm_hint_page = (0x30000000u - VM_BASE) / VM_PAGE;
static int g_vm_use_core = -1;

static bool vm_use_core(void) {
  if (g_vm_use_core < 0) {
    g_vm_use_core = (sab_guest_reserve != NULL && sab_guest_commit != NULL &&
                     sab_guest_release != NULL)
                        ? 1
                        : 0;
  }
  return g_vm_use_core != 0;
}

static struct vm_reservation* vm_find_reservation(uint32_t base) {
  for (int i = 0; i < MAX_VM_RESERVATIONS; ++i) {
    if (g_vm_reservations[i].used && g_vm_reservations[i].base == base) {
      return &g_vm_reservations[i];
    }
  }
  return NULL;
}

static struct vm_reservation* vm_reservation_containing(uint32_t va) {
  for (int i = 0; i < MAX_VM_RESERVATIONS; ++i) {
    if (!g_vm_reservations[i].used) continue;
    if (va >= g_vm_reservations[i].base &&
        va < g_vm_reservations[i].base + g_vm_reservations[i].size) {
      return &g_vm_reservations[i];
    }
  }
  return NULL;
}

static uint32_t vm_local_reserve(uint32_t size, uint32_t hint) {
  if (size == 0) return 0;
  uint32_t pages = (size + VM_PAGE - 1u) / VM_PAGE;
  if (pages == 0 || pages > VM_PAGE_COUNT) return 0;
  uint32_t base_page;
  if (hint != 0) {
    if (hint < VM_BASE || hint >= VM_LIMIT) return 0;
    uint32_t page = ((hint & ~(VM_PAGE - 1u)) - VM_BASE) / VM_PAGE;
    if (page + pages > VM_PAGE_COUNT) return 0;
    for (uint32_t i = 0; i < pages; ++i) {
      if (g_vm_state[page + i] != VM_PAGE_FREE) return 0;
    }
    base_page = page;
  } else {
    bool found = false;
    for (uint32_t start = g_vm_hint_page; start + pages <= VM_PAGE_COUNT; ++start) {
      bool ok = true;
      for (uint32_t i = 0; i < pages; ++i) {
        if (g_vm_state[start + i] != VM_PAGE_FREE) {
          ok = false;
          start += i;
          break;
        }
      }
      if (ok) {
        base_page = start;
        found = true;
        break;
      }
    }
    if (!found) return 0;
  }
  struct vm_reservation* slot = NULL;
  for (int i = 0; i < MAX_VM_RESERVATIONS; ++i) {
    if (!g_vm_reservations[i].used) {
      slot = &g_vm_reservations[i];
      break;
    }
  }
  if (slot == NULL) return 0;
  for (uint32_t i = 0; i < pages; ++i) g_vm_state[base_page + i] = VM_PAGE_RESERVED;
  slot->used = true;
  slot->base = VM_BASE + base_page * VM_PAGE;
  slot->size = pages * VM_PAGE;
  g_vm_hint_page = base_page + pages;
  return slot->base;
}

static bool vm_local_commit(uint32_t va, uint32_t size) {
  if (size == 0) return true;
  uint32_t start = va & ~(VM_PAGE - 1u);
  uint64_t end64 = ((uint64_t)va + size + VM_PAGE - 1u) & ~(uint64_t)(VM_PAGE - 1u);
  if (start < VM_BASE || end64 > VM_LIMIT) return false;
  uint32_t first = (start - VM_BASE) / VM_PAGE;
  uint32_t count = (uint32_t)((end64 - start) / VM_PAGE);
  for (uint32_t i = 0; i < count; ++i) {
    if (g_vm_state[first + i] == VM_PAGE_FREE) return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    if (g_vm_state[first + i] == VM_PAGE_RESERVED) {
      memset(SAB_G2H(VM_BASE + (first + i) * VM_PAGE), 0, VM_PAGE);
      g_vm_state[first + i] = VM_PAGE_COMMITTED;
    }
  }
  return true;
}

static bool vm_local_decommit(uint32_t va, uint32_t size) {
  uint32_t start = va & ~(VM_PAGE - 1u);
  if (size == 0) {
    struct vm_reservation* r = vm_reservation_containing(va);
    if (r == NULL) return false;
    size = r->base + r->size - start;
  }
  uint64_t end64 = ((uint64_t)va + size + VM_PAGE - 1u) & ~(uint64_t)(VM_PAGE - 1u);
  if (start < VM_BASE || end64 > VM_LIMIT) return false;
  uint32_t first = (start - VM_BASE) / VM_PAGE;
  uint32_t count = (uint32_t)((end64 - start) / VM_PAGE);
  for (uint32_t i = 0; i < count; ++i) {
    if (g_vm_state[first + i] != VM_PAGE_COMMITTED) return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    memset(SAB_G2H(VM_BASE + (first + i) * VM_PAGE), 0, VM_PAGE);
    g_vm_state[first + i] = VM_PAGE_RESERVED;
  }
  return true;
}

static bool vm_local_release(uint32_t va) {
  struct vm_reservation* r = vm_find_reservation(va);
  if (r == NULL) return false;
  uint32_t first = (r->base - VM_BASE) / VM_PAGE;
  uint32_t pages = r->size / VM_PAGE;
  for (uint32_t i = 0; i < pages; ++i) g_vm_state[first + i] = VM_PAGE_FREE;
  r->used = false;
  return true;
}

void k32_VirtualAlloc(void) {
  uint32_t hint = ARG(0);
  uint32_t size = ARG(1);
  uint32_t type = ARG(2);
  bool reserve = (type & MEM_RESERVE) != 0;
  bool commit = (type & MEM_COMMIT) != 0;
  if (size == 0 || (!reserve && !commit)) {
    k32_set_last_error(ERROR_INVALID_PARAMETER);
    g_eax = 0;
    return;
  }
  if (size > (VM_LIMIT - VM_BASE)) {
    k32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    g_eax = 0;
    return;
  }
  uint32_t rounded = align_up(size, VM_PAGE);
  if (rounded < size) rounded = size;

  if (vm_use_core()) {
    uint32_t base;
    if (reserve) {
      base = sab_guest_reserve(rounded, hint);
      if (base == 0) {
        k32_set_last_error(hint ? ERROR_INVALID_ADDRESS : ERROR_OUTOFMEMORY);
        g_eax = 0;
        return;
      }
      if (commit && !sab_guest_commit(base, rounded)) {
        sab_guest_release(base);
        k32_set_last_error(ERROR_OUTOFMEMORY);
        g_eax = 0;
        return;
      }
    } else {
      if (hint == 0) {
        k32_set_last_error(ERROR_INVALID_ADDRESS);
        g_eax = 0;
        return;
      }
      base = hint;
      if (!sab_guest_commit(base, rounded)) {
        k32_set_last_error(ERROR_INVALID_ADDRESS);
        g_eax = 0;
        return;
      }
    }
    g_eax = base;
    return;
  }

  if (reserve) {
    uint32_t base = vm_local_reserve(rounded, hint);
    if (base == 0) {
      k32_set_last_error(hint ? ERROR_INVALID_ADDRESS : ERROR_OUTOFMEMORY);
      g_eax = 0;
      return;
    }
    if (commit && !vm_local_commit(base, rounded)) {
      vm_local_release(base);
      k32_set_last_error(ERROR_OUTOFMEMORY);
      g_eax = 0;
      return;
    }
    g_eax = base;
    return;
  }

  if (hint == 0) {
    k32_set_last_error(ERROR_INVALID_ADDRESS);
    g_eax = 0;
    return;
  }
  if (!vm_local_commit(hint, rounded)) {
    k32_set_last_error(ERROR_INVALID_ADDRESS);
    g_eax = 0;
    return;
  }
  g_eax = hint;
}

void k32_VirtualFree(void) {
  uint32_t va = ARG(0);
  uint32_t size = ARG(1);
  uint32_t type = ARG(2);
  if (type & MEM_RELEASE) {
    bool ok = vm_use_core() ? sab_guest_release(va) : vm_local_release(va);
    if (!ok) k32_set_last_error(ERROR_INVALID_ADDRESS);
    g_eax = ok ? 1 : 0;
    return;
  }
  if (type & MEM_DECOMMIT) {
    bool ok;
    if (vm_use_core()) {
      ok = (sab_guest_decommit != NULL) ? sab_guest_decommit(va, size) : false;
    } else {
      ok = vm_local_decommit(va, size);
    }
    if (!ok) k32_set_last_error(ERROR_INVALID_ADDRESS);
    g_eax = ok ? 1 : 0;
    return;
  }
  k32_set_last_error(ERROR_INVALID_PARAMETER);
  g_eax = 0;
}

bool k32_vm_committed(uint32_t va, uint32_t size) {
  if (size == 0) return true;
  if (sab_guest_is_committed != NULL) return sab_guest_is_committed(va, size);
  if (vm_use_core()) return true;

  uint64_t end = (uint64_t)va + size;
  if (end > 0xFFFFFFFFull) return false;
  if (va < VM_BASE || va >= VM_LIMIT) return true; /* heap allocator / image */
  if (end > VM_LIMIT) return false;

  bool inside_reservation = false;
  for (int i = 0; i < MAX_VM_RESERVATIONS; ++i) {
    struct vm_reservation* r = &g_vm_reservations[i];
    if (!r->used) continue;
    uint32_t r_end = r->base + r->size;
    if ((va >= r->base && va < r_end) || (end > r->base && end <= r_end) ||
        (va <= r->base && end >= r_end)) {
      inside_reservation = true;
      uint32_t first_page = (va < r->base ? r->base : va);
      uint32_t last_page = (uint32_t)(end > r_end ? r_end : end);
      uint32_t first = (first_page - VM_BASE) / VM_PAGE;
      uint32_t last = (last_page + VM_PAGE - 1u) / VM_PAGE;
      if (last > VM_PAGE_COUNT) last = VM_PAGE_COUNT;
      for (uint32_t p = first; p < last; ++p) {
        if (g_vm_state[p] != VM_PAGE_COMMITTED) return false;
      }
    }
  }
  if (!inside_reservation) return true; /* ordinary guest heap allocation */
  return true;
}

/* ── IsBad* probes ────────────────────────────────────────────────────── */
static bool range_overflows(uint32_t va, uint32_t size) {
  return (uint64_t)va + size > 0x100000000ull;
}

static bool in_known_readable_range(uint32_t va, uint32_t size) {
  /* TEB/PEB, PE image, main stack, and the guest heap region. */
  struct range {
    uint32_t begin, end;
  };
  static const struct range ranges[] = {
      {0x00010000u, 0x00012000u}, {0x00400000u, 0x009D2000u},
      {0x01000000u, 0x01800000u}, {0x02000000u, 0x40000000u},
  };
  for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); ++i) {
    if (va >= ranges[i].begin && (uint64_t)va + size <= ranges[i].end) return true;
  }
  return false;
}

static bool is_bad_read(uint32_t va, uint32_t size) {
  if (size == 0) return false;
  if (va < 0x10000u) return true;
  if (range_overflows(va, size)) return true;
  if (in_known_readable_range(va, size)) {
    if (va >= VM_BASE && va < VM_LIMIT && !k32_vm_committed(va, size)) return true;
    return false;
  }
  if (k32_view_covers(va, size)) return false;
  if (va >= 0x40000000u && va < 0x50000000u) return true;
  return true;
}

void k32_IsBadReadPtr(void) {
  g_eax = is_bad_read(ARG(0), ARG(1)) ? 1 : 0;
}

void k32_IsBadWritePtr(void) {
  uint32_t va = ARG(0);
  uint32_t size = ARG(1);
  if (size == 0) {
    g_eax = 0;
    return;
  }
  if (va < 0x10000u || range_overflows(va, size)) {
    g_eax = 1;
    return;
  }
  /* The image itself is writable in the guest model, so the same ranges as
   * reads apply; code-only host VAs are not writable. */
  if (va >= 0xFE000000u) {
    g_eax = 1;
    return;
  }
  g_eax = is_bad_read(va, size) ? 1 : 0;
}

void k32_IsBadCodePtr(void) {
  uint32_t va = ARG(0);
  bool ok = (va >= 0x00400000u && va < 0x009D2000u) ||
            (va >= 0xFE000000u && va < 0xFF000000u);
  g_eax = ok ? 0 : 1;
}
