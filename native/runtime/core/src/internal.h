/* Internal declarations shared between runtime/core translation units. */
#ifndef SAB_CORE_INTERNAL_H
#define SAB_CORE_INTERNAL_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "sab_core.h"

/* One lock covers the heap and the page-allocation tracker so that their
 * ranges never race (the heap grows up, the VirtualAlloc arena grows down). */
extern pthread_mutex_t g_mem_lock;
extern uint32_t g_heap_committed_top;

/* malloc-backed copy of a host string; aborts on OOM. */
char* sab_core_strdup(const char* s);

/* Logs one already-formatted line to stderr and the log file. */
void sab_core_log_line(const char* text);

/* SEH helpers used by call.c to intercept the final continuation jump. */
bool sab_core_seh_take_pending(uint32_t va);

/* Host-function lookup for the dispatcher. */
sab_fn sab_core_host_fn_at(uint32_t va, uint32_t* arg_bytes);

#endif /* SAB_CORE_INTERNAL_H */
