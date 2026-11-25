/* The guest machine's register file and memory base.  These globals are the
 * contract declared in sab/guest.h; runtime/testsupport/fake_core.c provides
 * the same symbols for module tests that do not link the real core. */
#include "sab/guest.h"

uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp;
uint32_t g_seh_ebp;
uint32_t g_fs_base;
uint32_t g_unhandled_exception_filter;
uint8_t* g_mem;
