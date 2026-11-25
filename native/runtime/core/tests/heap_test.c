/* Guest heap: alignment, zeroing, realloc, coalescing, stress and threads. */
#include "test_common.h"

#include <pthread.h>
#include <string.h>

#define N 512

static void* worker(void* arg) {
  uint32_t seed = (uint32_t)(uintptr_t)arg;
  uint32_t blocks[8];
  for (unsigned round = 0; round < 200; ++round) {
    for (unsigned i = 0; i < 8; ++i) {
      uint32_t size = 16 + ((seed * 131u + round * 17u + i * 37u) % 1024u);
      blocks[i] = sab_guest_alloc(size, 16);
      CHECK(blocks[i] != 0);
      memset(g_mem + blocks[i], (int)(seed + i), size);
      CHECK(sab_core_heap_size(blocks[i]) >= size);
    }
    for (unsigned i = 0; i < 8; ++i) {
      uint32_t size = 16 + ((seed * 131u + round * 17u + i * 37u) % 1024u);
      for (uint32_t j = 0; j < size; ++j) {
        CHECK(g_mem[blocks[i] + j] == (uint8_t)(seed + i));
      }
      sab_guest_free(blocks[i]);
    }
  }
  return NULL;
}

int main(void) {
  test_core_init();

  uint32_t a = sab_guest_alloc(64, 16);
  CHECK(a != 0);
  CHECK((a & 15u) == 0);
  for (unsigned i = 0; i < 64; ++i) CHECK(g_mem[a + i] == 0);
  memset(g_mem + a, 0xAA, 64);
  sab_guest_free(a);

  uint32_t b = sab_guest_alloc(64, 16);
  CHECK(b == a); /* freed block is reused */
  for (unsigned i = 0; i < 64; ++i) CHECK(g_mem[b + i] == 0);
  sab_guest_free(b);

  for (uint32_t align = 16; align <= (1u << 20); align <<= 1) {
    uint32_t p = sab_guest_alloc(123, align);
    CHECK(p != 0);
    CHECK((p & (align - 1u)) == 0);
    CHECK(sab_core_heap_size(p) >= 123);
    for (unsigned i = 0; i < 123; ++i) CHECK(g_mem[p + i] == 0);
    memset(g_mem + p, 0x55, 123);
    sab_guest_free(p);
  }

  uint32_t s = sab_guest_strdup("hello core");
  CHECK(s != 0);
  CHECK(strcmp((const char*)g_mem + s, "hello core") == 0);
  sab_guest_free(s);

  uint32_t r = sab_guest_alloc(100, 16);
  CHECK(r != 0);
  memset(g_mem + r, 'A', 100);
  r = sab_core_heap_realloc(r, 4000);
  CHECK(r != 0);
  for (unsigned i = 0; i < 100; ++i) CHECK(g_mem[r + i] == 'A');
  CHECK(sab_core_heap_size(r) >= 4000);
  sab_guest_free(r);

  /* A medium stress pass with pattern verification across a free/realloc mix. */
  static uint32_t blocks[N];
  static uint32_t sizes[N];
  for (unsigned i = 0; i < N; ++i) {
    sizes[i] = 8 + (i * 37u) % 400u;
    blocks[i] = sab_guest_alloc(sizes[i], 16);
    CHECK(blocks[i] != 0);
    memset(g_mem + blocks[i], (int)(i & 0xff), sizes[i]);
  }
  for (unsigned i = 0; i < N; i += 2) {
    sab_guest_free(blocks[i]);
    blocks[i] = 0;
  }
  for (unsigned i = 1; i < N; i += 4) {
    sab_guest_free(blocks[i]);
    blocks[i] = 0;
  }
  for (unsigned i = 0; i < N; ++i) {
    if (blocks[i] == 0) continue;
    for (uint32_t j = 0; j < sizes[i]; ++j) {
      CHECK(g_mem[blocks[i] + j] == (uint8_t)(i & 0xff));
    }
  }
  for (unsigned i = 0; i < N; ++i) {
    if (blocks[i] != 0) sab_guest_free(blocks[i]);
  }

  /* Everything is free now; a 2 MiB allocation must fit in the coalesced
   * initial 4 MiB chunk without growing the heap. */
  uint32_t committed_before = 0, free_before = 0, live = 0;
  sab_core_heap_stats(&committed_before, &free_before, &live);
  CHECK(live == 0);
  CHECK(free_before >= 2u << 20);
  uint32_t big = sab_guest_alloc(2u << 20, 16);
  CHECK(big != 0);
  uint32_t committed_after = 0, free_after = 0;
  sab_core_heap_stats(&committed_after, &free_after, &live);
  CHECK(committed_after == committed_before);
  CHECK(live == 1);
  CHECK(g_mem[big] == 0);
  CHECK(g_mem[big + ((2u << 20) - 1)] == 0);
  sab_guest_free(big);

  /* Invalid frees are diagnosed but do not kill the process. */
  sab_guest_free(0);
  sab_guest_free(0xDEADBEEFu);
  uint32_t again = sab_guest_alloc(32, 16);
  CHECK(again != 0);
  sab_guest_free(again);

  /* Randomized allocate/free/realloc mix over a small slot table. */
  {
    enum { SLOTS = 256 };
    static uint32_t live_va[SLOTS];
    static uint32_t live_size[SLOTS];
    static uint8_t live_fill[SLOTS];
    uint32_t rng = 0x13579BDFu;
    for (unsigned step = 0; step < 8000; ++step) {
      rng = rng * 1664525u + 1013904223u;
      unsigned slot = (rng >> 8) % SLOTS;
      if (live_va[slot] == 0) {
        uint32_t size = 1 + ((rng >> 16) & 511u);
        uint32_t align = 1u << ((rng >> 28) & 5u); /* 1..16 */
        uint32_t va = sab_guest_alloc(size, align);
        CHECK(va != 0);
        CHECK((va & (align - 1u)) == 0);
        live_fill[slot] = (uint8_t)(slot + step);
        memset(g_mem + va, live_fill[slot], size);
        live_va[slot] = va;
        live_size[slot] = size;
      } else {
        CHECK((live_va[slot] & 15u) == 0);
        for (uint32_t i = 0; i < live_size[slot]; ++i) {
          CHECK(g_mem[live_va[slot] + i] == live_fill[slot]);
        }
        if (rng & 1u) {
          sab_guest_free(live_va[slot]);
          live_va[slot] = 0;
        } else {
          uint32_t size = 1 + ((rng >> 16) & 511u);
          uint32_t va = sab_core_heap_realloc(live_va[slot], size);
          CHECK(va != 0);
          uint32_t keep = size < live_size[slot] ? size : live_size[slot];
          for (uint32_t i = 0; i < keep; ++i) {
            CHECK(g_mem[va + i] == live_fill[slot]);
          }
          live_fill[slot] = (uint8_t)(live_fill[slot] + 1);
          memset(g_mem + va, live_fill[slot], size);
          live_va[slot] = va;
          live_size[slot] = size;
        }
      }
    }
    for (unsigned slot = 0; slot < SLOTS; ++slot) {
      if (live_va[slot] == 0) continue;
      for (uint32_t i = 0; i < live_size[slot]; ++i) {
        CHECK(g_mem[live_va[slot] + i] == live_fill[slot]);
      }
      sab_guest_free(live_va[slot]);
    }
    sab_core_heap_stats(NULL, NULL, &live);
    CHECK(live == 0);
  }

  pthread_t threads[4];
  for (unsigned i = 0; i < 4; ++i) {
    CHECK(pthread_create(&threads[i], NULL, worker, (void*)(uintptr_t)(i + 1)) == 0);
  }
  for (unsigned i = 0; i < 4; ++i) CHECK(pthread_join(threads[i], NULL) == 0);

  sab_core_heap_stats(NULL, NULL, &live);
  CHECK(live == 0);
  puts("heap_test: ok");
  return 0;
}
