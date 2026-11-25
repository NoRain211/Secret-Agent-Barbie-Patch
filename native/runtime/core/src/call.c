/* Indirect-call dispatch between recompiled guest code and host bridges. */
#include "internal.h"

#include <string.h>

#define SAB_SENTINEL 0xDEADC0DEu

static bool g_trace_icall;
/* Innermost host function currently executing (nested calls are possible
 * through host callbacks).  Not thread-local: the guest is single-threaded
 * and audio callbacks never re-enter guest code. */
static const char* g_current_host_fn_name;

void sab_core_trace_icall(bool enable) { g_trace_icall = enable; }

const char* sab_core_current_host_fn_name(void) { return g_current_host_fn_name; }

sab_fn sab_core_lookup_recomp(uint32_t va) {
  if (va == 0 || sab_recomp_func_count == 0) return NULL;
  size_t lo = 0;
  size_t hi = sab_recomp_func_count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    uint32_t entry_va = sab_recomp_funcs[mid].va;
    if (entry_va == va) return sab_recomp_funcs[mid].fn;
    if (entry_va < va) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return NULL;
}

uint32_t sab_core_nearest_recomp(uint32_t va) {
  if (sab_recomp_func_count == 0) return 0;
  size_t lo = 0;
  size_t hi = sab_recomp_func_count;
  uint32_t best = 0;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    uint32_t entry_va = sab_recomp_funcs[mid].va;
    if (entry_va <= va) {
      best = entry_va;
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return best;
}

bool sab_core_validate_func_table(void) {
  if (sab_recomp_func_count == 0) return true;
  for (size_t i = 0; i < sab_recomp_func_count; ++i) {
    if (sab_recomp_funcs[i].fn == NULL) {
      sab_log("dispatch: function table entry %zu has a null body", i);
      return false;
    }
    if (i != 0 && sab_recomp_funcs[i].va <= sab_recomp_funcs[i - 1].va) {
      sab_log("dispatch: function table is not sorted at entry %zu (0x%08x then 0x%08x)",
              i, sab_recomp_funcs[i - 1].va, sab_recomp_funcs[i].va);
      return false;
    }
  }
  return true;
}

static bool is_host_va(uint32_t va) {
  if (va < SAB_HOST_FN_BASE || va >= SAB_HOST_FN_LIMIT) return false;
  return ((va - SAB_HOST_FN_BASE) % SAB_HOST_FN_STRIDE) == 0;
}

static _Noreturn void unknown_target(uint32_t va) {
  uint32_t caller = 0;
  if (g_mem != NULL && g_esp >= SAB_STACK_BASE && g_esp + 4 <= SAB_STACK_TOP) {
    caller = sab_rd32(g_esp);
  }
  sab_fatal("icall: unknown target VA 0x%08x (caller return 0x%08x, nearest recompiled 0x%08x)",
            va, caller, sab_core_nearest_recomp(caller));
}

void sab_icall(uint32_t va) {
  /* --trace-icall logs host (runtime) calls with their names and results;
   * calls between recompiled functions are too frequent to be useful. */
  if (g_trace_icall && va >= SAB_HOST_FN_BASE && va < SAB_HOST_FN_LIMIT) {
    uint32_t caller = 0;
    if (g_mem != NULL && g_esp >= SAB_STACK_BASE && g_esp + 4 <= SAB_STACK_TOP) {
      caller = sab_rd32(g_esp);
    }
    const char* name = is_host_va(va) ? sab_core_host_fn_name(va) : NULL;
    sab_log("call %s from 0x%08x", name ? name : "?", caller);
  }

  if (sab_core_seh_take_pending(va)) sab_seh_resume_pending();

  if (va >= SAB_HOST_FN_BASE && va < SAB_HOST_FN_LIMIT) {
    if (!is_host_va(va)) unknown_target(va);
    uint32_t arg_bytes = 0;
    sab_fn fn = sab_core_host_fn_at(va, &arg_bytes);
    if (fn == NULL) unknown_target(va);

    (void)sab_pop(); /* return address, as a callee's ret would */
    uint32_t saved_ebx = g_ebx, saved_esi = g_esi, saved_edi = g_edi;
    const char* saved_name = g_current_host_fn_name;
    g_current_host_fn_name = sab_core_host_fn_name(va);
    fn();
    if (g_trace_icall) sab_log("  %s -> 0x%08x", g_current_host_fn_name, g_eax);
    g_current_host_fn_name = saved_name;
    g_ebx = saved_ebx;
    g_esi = saved_esi;
    g_edi = saved_edi;
    g_esp += arg_bytes;
    return;
  }

  sab_fn fn = sab_core_lookup_recomp(va);
  if (fn != NULL) {
    fn();
    return;
  }
  unknown_target(va);
}

void sab_ijump(uint32_t va) {
  if (g_trace_icall) {
    sab_log("ijump 0x%08x", va);
  }
  if (sab_core_seh_take_pending(va)) sab_seh_resume_pending();

  sab_fn fn = sab_core_lookup_recomp(va);
  if (fn != NULL) {
    fn();
    return;
  }
  if (va >= SAB_HOST_FN_BASE && va < SAB_HOST_FN_LIMIT) {
    /* A tail jump to an import thunk: the bridge still has to pop the
     * original function's return address and its own stdcall arguments. */
    sab_icall(va);
    return;
  }
  unknown_target(va);
}

uint32_t sab_call_guest(uint32_t va, int nargs, const uint32_t* args) {
  if (nargs < 0 || nargs > 256) {
    sab_fatal("call_guest: invalid argument count %d", nargs);
  }
  if (va == 0 || va == UINT32_MAX) {
    sab_fatal("call_guest: invalid target VA 0x%08x", va);
  }
  if (nargs > 0 && args == NULL) {
    sab_fatal("call_guest: %d arguments but args is NULL", nargs);
  }

  uint32_t saved_esp = g_esp;
  uint32_t saved_ebx = g_ebx, saved_esi = g_esi, saved_edi = g_edi;
  for (int i = nargs - 1; i >= 0; --i) sab_push(args[i]);
  sab_push(SAB_SENTINEL);
  sab_icall(va);
  g_esp = saved_esp;
  g_ebx = saved_ebx;
  g_esi = saved_esi;
  g_edi = saved_edi;
  return g_eax;
}
