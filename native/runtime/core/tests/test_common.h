/* Shared helpers for runtime/core unit tests (no game files, no display). */
#ifndef SAB_CORE_TEST_COMMON_H
#define SAB_CORE_TEST_COMMON_H

#include <setjmp.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "sab/guest.h"
#include "sab_core.h"

#define CHECK(cond)                                                           \
  do {                                                                        \
    if (!(cond)) {                                                            \
      fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
      exit(1);                                                                \
    }                                                                         \
  } while (0)

void test_core_init(void);
/* Forks a child, calls `fn`, and asserts the child died from `signal`. */
void test_expect_signal(void (*fn)(void), int signal_number);
/* mkdtemp() under $TMPDIR; returns a malloc'd path. */
char* test_make_temp_dir(void);

#endif
