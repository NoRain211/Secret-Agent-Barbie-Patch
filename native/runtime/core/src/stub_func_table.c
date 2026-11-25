/* Stub dispatch table for builds without recompiled sources.  The executable
 * refuses to start when this table is used (see main.c). */
#include "sab/guest.h"

const struct sab_func_entry sab_recomp_funcs[1] = {{0, NULL}};
const size_t sab_recomp_func_count = 0;
const uint32_t sab_recomp_entry_va = 0;
