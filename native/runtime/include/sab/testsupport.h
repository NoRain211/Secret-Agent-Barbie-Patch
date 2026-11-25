/* Test helpers provided by runtime/testsupport (sab_fake_core). Link module
 * unit tests against sab_fake_core instead of the real core. */
#ifndef SAB_TESTSUPPORT_H
#define SAB_TESTSUPPORT_H

#include <stdbool.h>
#include <stdint.h>

#include "sab/guest.h"

/* Maps guest memory and sets up an empty stack and TEB. Call first. */
void sab_test_init(void);
/* Calls a guest-callable VA (an export or host function) with stdcall args. */
uint32_t sab_test_call(uint32_t va, int nargs, ...);
/* Calls COM method `method_index` of `object` (this is passed for you). */
uint32_t sab_test_com_call(uint32_t object, uint32_t method_index, int nargs, ...);

#define SAB_CHECK(cond)                                                       \
  do {                                                                        \
    if (!(cond)) sab_fatal("%s:%d: check failed: %s", __FILE__, __LINE__, #cond); \
  } while (0)

#endif
