/* Guest heap allocator: boundary-tagged blocks with a first-fit free list,
 * forward/backward coalescing, 16-byte alignment, and lazy chunk commit.
 *
 * Layout of a block (all VAs are offsets into g_mem):
 *
 *   +0x00  uint32_t size_used   total block size incl. header, bit0 = used
 *   +0x04  uint32_t prev_size   size of the previous physical block
 *   +0x08  uint32_t free_next   free-list next (free blocks only)
 *   +0x0c  uint32_t free_prev   free-list prev (free blocks only)
 *   +0x10  payload
 *
 * Blocks are multiples of 16 bytes.  The list is address-ordered, which makes
 * coalescing deterministic and keeps the first-fit walk cache-friendly.
 */
#include "internal.h"

#include <string.h>

#define HEAP_BASE SAB_HEAP_BASE
#define HEAP_LIMIT SAB_HEAP_LIMIT
#define BLK_HDR 16u
#define MIN_BLK 32u
#define USED_BIT 1u
#define ALIGN_MAGIC 0x53414241u /* "SABA" in an over-aligned payload prefix */

static uint32_t g_free_head; /* header VA of the first free block, 0 if none */
static uint32_t g_heap_last_va;
static uint32_t g_heap_last_size;
static uint32_t g_live_blocks;

static uint32_t blk_size(uint32_t va) {
  return sab_rd32(va) & ~USED_BIT;
}

static bool blk_used(uint32_t va) {
  return (sab_rd32(va) & USED_BIT) != 0;
}

static void blk_set(uint32_t va, uint32_t size, bool used) {
  sab_wr32(va, size | (used ? USED_BIT : 0));
}

/* ── Free list ──────────────────────────────────────────────────────────── */

static void free_insert(uint32_t block) {
  uint32_t prev = 0;
  uint32_t cur = g_free_head;
  while (cur != 0 && cur < block) {
    prev = cur;
    cur = sab_rd32(cur + 8);
  }
  sab_wr32(block + 8, cur);
  sab_wr32(block + 12, prev);
  if (prev != 0) {
    sab_wr32(prev + 8, block);
  } else {
    g_free_head = block;
  }
  if (cur != 0) sab_wr32(cur + 12, block);
}

static void free_remove(uint32_t block) {
  uint32_t next = sab_rd32(block + 8);
  uint32_t prev = sab_rd32(block + 12);
  if (prev != 0) {
    sab_wr32(prev + 8, next);
  } else {
    g_free_head = next;
  }
  if (next != 0) sab_wr32(next + 12, prev);
  sab_wr32(block + 8, 0);
  sab_wr32(block + 12, 0);
}

static uint32_t free_find(uint32_t need) {
  for (uint32_t cur = g_free_head; cur != 0; cur = sab_rd32(cur + 8)) {
    if (blk_size(cur) >= need) return cur;
  }
  return 0;
}

/* ── Growth ─────────────────────────────────────────────────────────────── */

static bool heap_grow_locked(uint32_t need) {
  uint32_t grow = 4u << 20; /* 4 MiB chunks */
  uint64_t wanted = (uint64_t)need + MIN_BLK;
  if (wanted > grow) {
    uint64_t rounded = (wanted + (64u << 10) - 1u) & ~((uint64_t)(64u << 10) - 1u);
    if (rounded > UINT32_MAX) return false;
    grow = (uint32_t)rounded;
  }
  if ((uint64_t)g_heap_committed_top + grow > HEAP_LIMIT) {
    if (g_heap_committed_top >= HEAP_LIMIT) return false;
    grow = HEAP_LIMIT - g_heap_committed_top;
  }
  if (grow < need) return false;
  if (!sab_core_mem_commit(g_heap_committed_top, grow, SAB_PAGE_READWRITE)) {
    return false;
  }

  uint32_t start = g_heap_committed_top;
  g_heap_committed_top += grow;

  if (g_heap_last_va != 0 && !blk_used(g_heap_last_va)) {
    /* Extend the trailing free block in place; no new header is needed. */
    uint32_t merged = blk_size(g_heap_last_va) + grow;
    blk_set(g_heap_last_va, merged, false);
    g_heap_last_size = merged;
    return true;
  }

  uint32_t prev_size = g_heap_last_size;
  blk_set(start, grow, false);
  sab_wr32(start + 4, prev_size);
  sab_wr32(start + 8, 0);
  sab_wr32(start + 12, 0);
  g_heap_last_va = start;
  g_heap_last_size = grow;
  free_insert(start);
  return true;
}

/* ── Allocation primitives (caller holds g_mem_lock) ─────────────────────── */

static uint32_t align_for(uint32_t align) {
  if (align <= 16) return 16;
  uint32_t p = 16;
  while (p < align) {
    if (p > (1u << 30)) return 0;
    p <<= 1;
  }
  return p;
}

/* Resolves the block header owning payload `va`, or 0. */
static uint32_t block_of_payload(uint32_t va) {
  if (va < HEAP_BASE + BLK_HDR || va >= g_heap_committed_top) return 0;
  if ((va & 15u) != 0) return 0;
  uint32_t direct = va - BLK_HDR;
  if (sab_rd32(va - 16) == ALIGN_MAGIC) {
    uint32_t block = sab_rd32(va - 12);
    if (block >= HEAP_BASE && block < g_heap_committed_top &&
        (block & 15u) == 0 && va >= block + BLK_HDR) {
      uint32_t bsize = blk_size(block);
      if (bsize >= MIN_BLK && (bsize & 15u) == 0 &&
          (uint64_t)block + bsize <= g_heap_committed_top &&
          va < block + bsize) {
        return block;
      }
    }
  }
  if (direct >= HEAP_BASE && (direct & 15u) == 0) {
    uint32_t dsize = blk_size(direct);
    if (dsize >= MIN_BLK && (dsize & 15u) == 0 &&
        (uint64_t)direct + dsize <= g_heap_committed_top) {
      return direct;
    }
  }
  return 0;
}

/* Splits `block` so that its used part is `need` bytes.  The remainder is
 * inserted on the free list. */
static void split_block_locked(uint32_t block, uint32_t need) {
  uint32_t total = blk_size(block);
  if (total < need + MIN_BLK) {
    blk_set(block, total, true);
    if (block == g_heap_last_va) g_heap_last_size = total;
    return;
  }
  uint32_t rest = block + need;
  uint32_t rest_size = total - need;
  blk_set(rest, rest_size, false);
  sab_wr32(rest + 4, need);
  sab_wr32(rest + 8, 0);
  sab_wr32(rest + 12, 0);
  uint32_t after = rest + rest_size;
  if (after < g_heap_committed_top) sab_wr32(after + 4, rest_size);
  if (block == g_heap_last_va) {
    g_heap_last_va = rest;
    g_heap_last_size = rest_size;
  }
  blk_set(block, need, true);
  free_insert(rest);
}

static uint32_t heap_alloc_locked(uint32_t size, uint32_t align) {
  if (size == 0) size = 1;
  align = align_for(align);
  if (align == 0) return 0;

  uint64_t need64 = (uint64_t)size + BLK_HDR;
  if (align > 16) {
    /* Room for the alignment prefix plus the worst-case padding. */
    need64 += (uint64_t)align + BLK_HDR;
  }
  need64 = (need64 + 15u) & ~(uint64_t)15u;
  if (need64 > UINT32_MAX) return 0;
  uint32_t block_size = (uint32_t)need64;
  if (block_size < MIN_BLK) block_size = MIN_BLK;

  uint32_t block = free_find(block_size);
  if (block == 0) {
    if (!heap_grow_locked(block_size)) return 0;
    block = free_find(block_size);
    if (block == 0) return 0;
  }

  free_remove(block);
  split_block_locked(block, block_size);
  /* split_block_locked may have shrunk the used part to block_size. */
  uint32_t usable_start = block + BLK_HDR;
  uint32_t returned = usable_start;
  uint32_t block_total = blk_size(block);
  if (align > 16) {
    uint64_t aligned64 = ((uint64_t)usable_start + align - 1u) &
                         ~((uint64_t)align - 1u);
    if (aligned64 > UINT32_MAX || aligned64 + size >
        (uint64_t)block + block_total) {
      sab_fatal("heap: over-aligned allocation overflow (align 0x%x size 0x%x)",
                align, size);
    }
    uint32_t aligned = (uint32_t)aligned64;
    if (aligned != usable_start) {
      /* Both prefix words live inside the allocated block. */
      if (aligned - 16 < usable_start) {
        sab_fatal("heap: impossible over-alignment prefix at 0x%08x", aligned);
      }
      sab_wr32(aligned - 16, ALIGN_MAGIC);
      sab_wr32(aligned - 12, block);
      returned = aligned;
    }
  }
  memset(g_mem + returned, 0, size);
  ++g_live_blocks;
  return returned;
}

static void heap_free_locked(uint32_t payload) {
  if (payload == 0) return;
  uint32_t block = block_of_payload(payload);
  if (block == 0 || !blk_used(block)) {
    sab_log("heap: invalid free of guest VA 0x%08x", payload);
    return;
  }
  uint32_t size = blk_size(block);
  blk_set(block, size, false);
  --g_live_blocks;

  /* Merge with the next physical block. */
  uint32_t next = block + size;
  if (next < g_heap_committed_top && !blk_used(next)) {
    uint32_t next_size = blk_size(next);
    free_remove(next);
    size += next_size;
    blk_set(block, size, false);
    uint32_t after = block + size;
    if (after < g_heap_committed_top) sab_wr32(after + 4, size);
    if (g_heap_last_va == next) {
      g_heap_last_va = block;
      g_heap_last_size = size;
    }
  }

  /* Merge with the previous physical block. */
  uint32_t prev_size = sab_rd32(block + 4);
  if (prev_size >= MIN_BLK && block >= HEAP_BASE + prev_size) {
    uint32_t prev = block - prev_size;
    if (!blk_used(prev)) {
      uint32_t prev_total = blk_size(prev);
      free_remove(prev);
      size += prev_total;
      blk_set(prev, size, false);
      uint32_t after = prev + size;
      if (after < g_heap_committed_top) sab_wr32(after + 4, size);
      if (g_heap_last_va == block) {
        g_heap_last_va = prev;
        g_heap_last_size = size;
      }
      block = prev;
    }
  }

  sab_wr32(block + 8, 0);
  sab_wr32(block + 12, 0);
  free_insert(block);
}

static uint32_t heap_size_locked(uint32_t payload) {
  uint32_t block = block_of_payload(payload);
  if (block == 0 || !blk_used(block)) return 0;
  uint32_t start = block + BLK_HDR;
  if (payload > start && sab_rd32(payload - 16) == ALIGN_MAGIC &&
      sab_rd32(payload - 12) == block) {
    start = payload;
  }
  uint32_t end = block + blk_size(block);
  if (end <= start) return 0;
  return end - start;
}

/* ── Public API ─────────────────────────────────────────────────────────── */

uint32_t sab_guest_alloc(uint32_t size, uint32_t align) {
  pthread_mutex_lock(&g_mem_lock);
  uint32_t va = heap_alloc_locked(size, align);
  pthread_mutex_unlock(&g_mem_lock);
  return va;
}

void sab_guest_free(uint32_t va) {
  pthread_mutex_lock(&g_mem_lock);
  heap_free_locked(va);
  pthread_mutex_unlock(&g_mem_lock);
}

uint32_t sab_guest_strdup(const char* s) {
  if (s == NULL) return 0;
  size_t len = strlen(s) + 1;
  if (len > UINT32_MAX) return 0;
  uint32_t va = sab_guest_alloc((uint32_t)len, 1);
  if (va != 0) memcpy(g_mem + va, s, len);
  return va;
}

uint32_t sab_core_heap_realloc(uint32_t va, uint32_t size) {
  if (va == 0) return sab_guest_alloc(size, 16);
  uint32_t old_size = sab_core_heap_size(va);
  if (old_size == 0) {
    sab_log("heap: realloc of invalid guest VA 0x%08x", va);
    return 0;
  }
  if (size <= old_size) return va;
  uint32_t fresh = sab_guest_alloc(size, 16);
  if (fresh == 0) return 0;
  memcpy(g_mem + fresh, g_mem + va, old_size);
  sab_guest_free(va);
  return fresh;
}

uint32_t sab_core_heap_size(uint32_t va) {
  pthread_mutex_lock(&g_mem_lock);
  uint32_t size = heap_size_locked(va);
  pthread_mutex_unlock(&g_mem_lock);
  return size;
}

bool sab_core_heap_owns(uint32_t va, uint32_t size) {
  uint64_t end = (uint64_t)va + size;
  pthread_mutex_lock(&g_mem_lock);
  bool owns = size != 0 && va >= HEAP_BASE && end <= g_heap_committed_top;
  pthread_mutex_unlock(&g_mem_lock);
  return owns;
}

void sab_core_heap_stats(uint32_t* committed_bytes, uint32_t* free_bytes,
                         uint32_t* live_blocks) {
  pthread_mutex_lock(&g_mem_lock);
  if (committed_bytes != NULL) {
    *committed_bytes = g_heap_committed_top - HEAP_BASE;
  }
  if (free_bytes != NULL) {
    uint32_t sum = 0;
    for (uint32_t cur = g_free_head; cur != 0; cur = sab_rd32(cur + 8)) {
      sum += blk_size(cur);
    }
    *free_bytes = sum;
  }
  if (live_blocks != NULL) *live_blocks = g_live_blocks;
  pthread_mutex_unlock(&g_mem_lock);
}
