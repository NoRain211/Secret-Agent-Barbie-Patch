/* Heap* and Virtual* tests. */
#include "test_common.h"

#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_DECOMMIT 0x4000u
#define MEM_RELEASE 0x8000u
#define PAGE_READWRITE 0x04u

static void test_heap_basic(void) {
  uint32_t heap = sab_test_call(k32("HeapCreate"), 3, 1u, 0x1000u, 0u);
  SAB_CHECK(heap != 0);

  uint32_t p = sab_test_call(k32("HeapAlloc"), 3, heap, 8u, 100u);
  SAB_CHECK(p != 0);
  SAB_CHECK((p & 7u) == 0);
  SAB_CHECK(sab_test_call(k32("HeapSize"), 3, heap, 0u, p) >= 100u);
  memset(SAB_G2H(p), 0x5A, 100);
  SAB_CHECK(sab_rd8(p + 99) == 0x5A);

  uint32_t bigger = sab_test_call(k32("HeapReAlloc"), 4, heap, 0u, p, 300u);
  SAB_CHECK(bigger != 0);
  SAB_CHECK(sab_test_call(k32("HeapSize"), 3, heap, 0u, bigger) >= 300u);
  SAB_CHECK(sab_rd8(bigger) == 0x5A);
  SAB_CHECK(sab_rd8(bigger + 99) == 0x5A);

  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, bigger) == 1);
  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, 0u) == 1);

  uint32_t zeroed = sab_test_call(k32("HeapAlloc"), 3, heap, 8u, 64u);
  SAB_CHECK(zeroed != 0);
  memset(SAB_G2H(zeroed), 0xCC, 64);
  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, zeroed) == 1);
  uint32_t again = sab_test_call(k32("HeapAlloc"), 3, heap, 8u, 64u);
  SAB_CHECK(again != 0);
  for (int i = 0; i < 64; ++i) SAB_CHECK(sab_rd8(again + (uint32_t)i) == 0);
  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, again) == 1);

  SAB_CHECK(sab_test_call(k32("HeapDestroy"), 1, heap) == 1);
  SAB_CHECK(sab_test_call(k32("HeapAlloc"), 3, heap, 0u, 16u) == 0);
}

static void test_heap_many(void) {
  uint32_t heap = sab_test_call(k32("HeapCreate"), 3, 0u, 0x1000u, 0u);
  SAB_CHECK(heap != 0);
  uint32_t ptrs[128];
  for (int i = 0; i < 128; ++i) {
    uint32_t size = (uint32_t)(i * 37 + 1);
    ptrs[i] = sab_test_call(k32("HeapAlloc"), 3, heap, 0u, size);
    SAB_CHECK(ptrs[i] != 0);
    SAB_CHECK(sab_test_call(k32("HeapSize"), 3, heap, 0u, ptrs[i]) >= size);
    sab_wr32(ptrs[i], (uint32_t)i);
  }
  for (int i = 0; i < 128; i += 2) {
    SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, ptrs[i]) == 1);
  }
  for (int i = 0; i < 128; i += 2) {
    uint32_t size = (uint32_t)(i * 37 + 1);
    uint32_t p = sab_test_call(k32("HeapAlloc"), 3, heap, 0u, size);
    SAB_CHECK(p != 0);
    sab_wr32(p, (uint32_t)(i + 1000));
  }
  for (int i = 1; i < 128; i += 2) {
    SAB_CHECK(sab_rd32(ptrs[i]) == (uint32_t)i);
  }
  for (int i = 0; i < 128; ++i) {
    if (i % 2 == 0) {
      /* The reused blocks were freed for the replacement allocations; they
       * live on, so only free the odd ones and the heap is destroyed. */
      continue;
    }
    SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, ptrs[i]) == 1);
  }
  SAB_CHECK(sab_test_call(k32("HeapDestroy"), 1, heap) == 1);
}

static void test_heap_realloc_move(void) {
  uint32_t heap = sab_test_call(k32("HeapCreate"), 3, 1u, 0x1000u, 0u);
  SAB_CHECK(heap != 0);
  uint32_t a = sab_test_call(k32("HeapAlloc"), 3, heap, 0u, 32u);
  uint32_t b = sab_test_call(k32("HeapAlloc"), 3, heap, 0u, 32u);
  SAB_CHECK(a != 0 && b != 0);
  for (int i = 0; i < 32; ++i) sab_wr8(a + (uint32_t)i, (uint8_t)i);
  uint32_t moved = sab_test_call(k32("HeapReAlloc"), 4, heap, 0u, a, 4096u);
  SAB_CHECK(moved != 0);
  SAB_CHECK(moved != a);
  for (int i = 0; i < 32; ++i) SAB_CHECK(sab_rd8(moved + (uint32_t)i) == (uint8_t)i);
  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, b) == 1);
  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, moved) == 1);
  SAB_CHECK(sab_test_call(k32("HeapDestroy"), 1, heap) == 1);
}

static void test_virtual_memory(void) {
  const uint32_t mb = 1024u * 1024u;
  uint32_t base = sab_test_call(k32("VirtualAlloc"), 4, 0u, mb, MEM_RESERVE,
                                PAGE_READWRITE);
  SAB_CHECK(base != 0);
  SAB_CHECK((base & 0xFFFu) == 0);

  uint32_t commit = base + 0x8000u;
  SAB_CHECK(sab_test_call(k32("VirtualAlloc"), 4, commit, 0x8000u, MEM_COMMIT,
                          PAGE_READWRITE) == commit);
  sab_wr32(commit, 0x11223344u);
  SAB_CHECK(sab_rd32(commit) == 0x11223344u);

  /* Committing outside a reservation fails with ERROR_INVALID_ADDRESS. */
  SAB_CHECK(sab_test_call(k32("VirtualAlloc"), 4, 0x12345000u, 0x1000u, MEM_COMMIT,
                          PAGE_READWRITE) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 487u);

  /* Reserving an already reserved range fails. */
  SAB_CHECK(sab_test_call(k32("VirtualAlloc"), 4, base, 0x1000u, MEM_RESERVE,
                          PAGE_READWRITE) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 487u);

  SAB_CHECK(sab_test_call(k32("VirtualFree"), 3, commit, 0x8000u, MEM_DECOMMIT) == 1);
  SAB_CHECK(sab_test_call(k32("VirtualAlloc"), 4, commit, 0x8000u, MEM_COMMIT,
                          PAGE_READWRITE) == commit);
  SAB_CHECK(sab_rd32(commit) == 0);

  SAB_CHECK(sab_test_call(k32("VirtualFree"), 3, base, 0u, MEM_RELEASE) == 1);
  SAB_CHECK(sab_test_call(k32("VirtualAlloc"), 4, commit, 0x1000u, MEM_COMMIT,
                          PAGE_READWRITE) == 0);

  uint32_t both = sab_test_call(k32("VirtualAlloc"), 4, 0u, 0x10000u,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  SAB_CHECK(both != 0);
  SAB_CHECK(sab_rd32(both) == 0);
  sab_wr32(both, 7);
  SAB_CHECK(sab_rd32(both) == 7);
  SAB_CHECK(sab_test_call(k32("VirtualFree"), 3, both, 0u, MEM_RELEASE) == 1);
}

/* Free blocks that are neighbours in the heap's list but not in memory (the
 * end of one chunk and the start of the next) must not merge: memory owned by
 * someone else lies between them. In the game, merged blocks overlapped a
 * DirectSound buffer object that was then zeroed by game code. */
static void test_heap_chunks_do_not_merge_across_foreign_memory(void) {
  uint32_t heap = sab_test_call(k32("HeapCreate"), 3, 0u, 0x1000u, 0u);
  SAB_CHECK(heap != 0);
  uint32_t a = sab_test_call(k32("HeapAlloc"), 3, heap, 0u, 0x8000u);
  SAB_CHECK(a != 0);
  uint32_t foreign = sab_guest_alloc(64, 16);
  memset(SAB_G2H(foreign), 0x5A, 64);
  uint32_t b = sab_test_call(k32("HeapAlloc"), 3, heap, 0u, 0x30000u); /* new chunk */
  SAB_CHECK(b > foreign);
  SAB_CHECK(sab_test_call(k32("HeapFree"), 3, heap, 0u, b) != 0);
  /* Larger than the free tail of the first chunk. */
  uint32_t size = 0x11000u;
  uint32_t c = sab_test_call(k32("HeapAlloc"), 3, heap, 8u /* ZERO_MEMORY */, size);
  SAB_CHECK(c != 0);
  SAB_CHECK(c + size <= foreign || c >= foreign + 64);
  for (int i = 0; i < 64; ++i) SAB_CHECK(sab_rd8(foreign + (uint32_t)i) == 0x5A);
  /* In-place growth must not swallow memory past the chunk either. */
  uint32_t d = sab_test_call(k32("HeapReAlloc"), 4, heap, 0x10u /* IN_PLACE_ONLY */, a, 0x20000u);
  SAB_CHECK(d == 0 || d + 0x20000u <= foreign);
  for (int i = 0; i < 64; ++i) SAB_CHECK(sab_rd8(foreign + (uint32_t)i) == 0x5A);
}

int main(void) {
  test_init();
  test_heap_chunks_do_not_merge_across_foreign_memory();
  test_heap_basic();
  test_heap_many();
  test_heap_realloc_move();
  test_virtual_memory();
  return 0;
}
