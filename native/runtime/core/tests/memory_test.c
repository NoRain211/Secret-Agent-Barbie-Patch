/* Memory map, protection and page-allocation tests. */
#include "test_common.h"

#include <signal.h>
#include <string.h>

static void write_guard_page(void) { *(volatile uint8_t*)(g_mem + 0x8000) = 1; }
static void write_zero_page(void) { *(volatile uint8_t*)(g_mem + 0) = 1; }

static uint32_t g_test_page;

static void write_test_page(void) { *(volatile uint8_t*)(g_mem + g_test_page) = 1; }

int main(void) {
  test_core_init();
  CHECK(g_mem != NULL);

  /* The null guard and the low 64 KiB are never committed. */
  CHECK(!sab_core_mem_accessible(0x8000u, 1, SAB_PAGE_READONLY));
  CHECK(!sab_core_mem_accessible(0u, 1, SAB_PAGE_READONLY));
  test_expect_signal(write_zero_page, SIGSEGV);
  test_expect_signal(write_guard_page, SIGSEGV);

  /* Raw commit/decommit. */
  g_test_page = 0x30000000u;
  CHECK(!sab_core_mem_accessible(g_test_page, 0x1000, SAB_PAGE_READONLY));
  CHECK(sab_core_mem_commit(g_test_page, 0x1000, SAB_PAGE_READWRITE));
  CHECK(sab_core_mem_accessible(g_test_page, 0x1000, SAB_PAGE_READONLY));
  CHECK(sab_core_mem_accessible(g_test_page, 0x1000, SAB_PAGE_READWRITE));
  CHECK(!sab_core_mem_accessible(g_test_page, 0x1000, SAB_PAGE_EXECUTE_READ));
  *(volatile uint8_t*)(g_mem + g_test_page) = 0x5A;
  CHECK(*(volatile uint8_t*)(g_mem + g_test_page) == 0x5A);
  CHECK(sab_core_mem_decommit(g_test_page, 0x1000));
  CHECK(!sab_core_mem_accessible(g_test_page, 0x1000, SAB_PAGE_READONLY));
  test_expect_signal(write_test_page, SIGSEGV);

  /* Reserve a range: committing only part of it must leave the rest faulting. */
  uint32_t range = sab_core_pages_reserve(0, 0x4000);
  CHECK(range != 0);
  CHECK(range >= SAB_PAGE_ARENA_BASE && range < SAB_PAGE_ARENA_END);
  CHECK(!sab_core_mem_accessible(range, 0x1000, SAB_PAGE_READONLY));
  CHECK(sab_core_pages_commit(range, 0x1000, SAB_PAGE_READWRITE));
  CHECK(sab_core_mem_accessible(range, 0x1000, SAB_PAGE_READWRITE));
  CHECK(!sab_core_mem_accessible(range + 0x1000, 0x1000, SAB_PAGE_READONLY));
  *(volatile uint32_t*)(g_mem + range) = 0xA5A5A5A5u;
  CHECK(*(volatile uint32_t*)(g_mem + range) == 0xA5A5A5A5u);
  g_test_page = range + 0x1000;
  test_expect_signal(write_test_page, SIGSEGV);
  CHECK(sab_core_pages_decommit(range, 0x1000));
  CHECK(!sab_core_mem_accessible(range, 0x1000, SAB_PAGE_READONLY));
  g_test_page = range;
  test_expect_signal(write_test_page, SIGSEGV);
  CHECK(sab_core_pages_free(range, 0));

  /* Freeing with size 0 releases the whole reservation, including subranges
   * created by a partial commit. */
  uint32_t group = sab_core_pages_reserve(0, 0x4000);
  CHECK(group != 0);
  CHECK(sab_core_pages_commit(group, 0x1000, SAB_PAGE_READWRITE));
  CHECK(sab_core_pages_free(group, 0));
  CHECK(sab_core_pages_reserve(group, 0x4000) == group);
  CHECK(sab_core_pages_free(group, 0));

  /* Hint-less page allocation, including reuse of a freed top-of-arena gap. */
  uint32_t page1 = sab_core_pages_alloc(0, 0x1000, SAB_PAGE_READWRITE);
  uint32_t page2 = sab_core_pages_alloc(0, 0x1000, SAB_PAGE_READWRITE);
  CHECK(page1 != 0 && page2 != 0 && page1 != page2);
  CHECK(sab_core_pages_free(page2, 0x1000));
  uint32_t page3 = sab_core_pages_alloc(0, 0x1000, SAB_PAGE_READWRITE);
  CHECK(page3 == page2);
  CHECK(sab_core_pages_free(page1, 0x1000));
  CHECK(sab_core_pages_free(page3, 0x1000));
  uint32_t page = sab_core_pages_alloc(0, 0x2000, SAB_PAGE_READWRITE);
  CHECK(page != 0);
  memset(g_mem + page, 0x33, 0x2000);
  CHECK(sab_core_pages_free(page, 0x2000));

  /* Fixed allocations outside the arena, and rejection of protected wedges. */
  uint32_t fixed = sab_core_pages_alloc(0x50000000u, 0x1000, SAB_PAGE_READWRITE);
  CHECK(fixed == 0x50000000u);
  CHECK(sab_core_pages_free(fixed, 0x1000));
  CHECK(sab_core_pages_alloc(0x00002000u, 0x1000, SAB_PAGE_READWRITE) == 0);
  CHECK(sab_core_pages_alloc(0x01000000u, 0x1000, SAB_PAGE_READWRITE) == 0);

  /* TEB, PEB and stack setup. */
  CHECK(sab_core_process_init(NULL));
  CHECK(sab_core_mem_accessible(SAB_TEB_VA, 0x10, SAB_PAGE_READONLY));
  CHECK(sab_core_mem_accessible(SAB_STACK_INITIAL_ESP, 4, SAB_PAGE_READWRITE));
  CHECK(!sab_core_mem_accessible(SAB_STACK_BASE - 4, 4, SAB_PAGE_READONLY));
  CHECK(g_fs_base == SAB_TEB_VA);
  CHECK(sab_rd32(g_fs_base + 0x00) == 0xFFFFFFFFu);
  CHECK(sab_rd32(g_fs_base + 0x04) == SAB_STACK_TOP);
  CHECK(sab_rd32(g_fs_base + 0x08) == SAB_STACK_BASE);
  CHECK(sab_rd32(g_fs_base + 0x18) == SAB_TEB_VA);
  CHECK(sab_rd32(g_fs_base + 0x2C) == SAB_TLS_ARRAY_VA);
  CHECK(sab_rd32(g_fs_base + 0x30) == SAB_PEB_VA);
  CHECK(sab_rd32(SAB_PEB_VA + 0x08) == sab_core_image_base());
  CHECK(sab_rd32(SAB_PEB_VA + 0x10) == SAB_PROCESS_PARAMS_VA);
  CHECK(g_esp == SAB_STACK_INITIAL_ESP);
  *(volatile uint32_t*)(g_mem + g_esp) = 0x1234u;
  CHECK(*(volatile uint32_t*)(g_mem + g_esp) == 0x1234u);

  /* The TEB TLS array is 64 zeroed dwords. */
  for (unsigned i = 0; i < SAB_TLS_SLOTS; ++i) {
    CHECK(sab_rd32(SAB_TLS_ARRAY_VA + i * 4) == 0);
  }

  /* The process parameters point at valid UTF-16 strings. */
  uint32_t cmd = sab_rd32(SAB_PROCESS_PARAMS_VA + 0x40 + 4);
  CHECK(cmd != 0);
  CHECK(sab_rd16(cmd) != 0);
  uint32_t curdir = sab_rd32(SAB_PROCESS_PARAMS_VA + 0x28);
  CHECK(curdir != 0);
  CHECK(sab_rd16(curdir) != 0);

  puts("memory_test: ok");
  return 0;
}
