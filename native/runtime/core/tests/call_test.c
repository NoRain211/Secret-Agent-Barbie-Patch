/* Indirect-call dispatch, stdcall/cdecl stack cleanup, and register saves. */
#include "test_common.h"

#include <signal.h>

static void guest_add(void) {
  /* A recompiled function still has its return address on the stack. */
  g_eax = sab_rd32(g_esp + 4) + sab_rd32(g_esp + 8);
  g_esp += 4 + 8; /* ret 8 */
}

static void guest_cdecl(void) {
  g_eax = 0x2222u;
  g_esp += 4; /* ret */
}

static void guest_clobber(void) {
  g_ebx = 0xEEEE0001u;
  g_esi = 0xEEEE0002u;
  g_edi = 0xEEEE0003u;
  g_eax = 0x3333u;
  g_esp += 4;
}

const struct sab_func_entry sab_recomp_funcs[] = {
    {0x00401000u, guest_add},
    {0x00401100u, guest_cdecl},
    {0x00401200u, guest_clobber},
};
const size_t sab_recomp_func_count = 3;
const uint32_t sab_recomp_entry_va = 0x00401000u;

static int g_host_add_calls;

static void host_add(void) {
  ++g_host_add_calls;
  g_eax = ARG(0) + ARG(1);
}

static void host_clobber(void) {
  g_ebx = 0xDDDD0001u;
  g_esi = 0xDDDD0002u;
  g_edi = 0xDDDD0003u;
  g_eax = 0x4444u;
}

static void call_unknown(void) { sab_icall(0x12345678u); }

int main(void) {
  test_core_init();

  CHECK(sab_core_validate_func_table());
  CHECK(sab_core_lookup_recomp(0x00401000u) == guest_add);
  CHECK(sab_core_lookup_recomp(0x00401100u) == guest_cdecl);
  CHECK(sab_core_lookup_recomp(0x00401101u) == NULL);
  CHECK(sab_core_nearest_recomp(0x00401150u) == 0x00401100u);
  CHECK(sab_core_nearest_recomp(0x00400000u) == 0);

  /* Recompiled stdcall target: the callee's ret 8 pops args + return. */
  uint32_t saved_esp = g_esp;
  sab_push(4);
  sab_push(3);
  sab_push(0xFFFFFFF0u);
  sab_icall(0x00401000u);
  CHECK(g_eax == 7);
  CHECK(g_esp == saved_esp);

  /* cdecl target: the caller would clean its arguments; here there are none. */
  saved_esp = g_esp;
  sab_push(0xFFFFFFF0u);
  sab_icall(0x00401100u);
  CHECK(g_eax == 0x2222u);
  CHECK(g_esp == saved_esp);

  /* Host bridge: dispatcher pops the return address and the stdcall args. */
  uint32_t host_add_va = sab_register_host_fn("host_add", host_add, 8);
  CHECK(host_add_va != 0);
  saved_esp = g_esp;
  sab_push(20);
  sab_push(10);
  sab_push(0xFFFFFFF0u);
  sab_icall(host_add_va);
  CHECK(g_eax == 30);
  CHECK(g_host_add_calls == 1);
  CHECK(g_esp == saved_esp);

  /* sab_call_guest pushes arguments right-to-left and restores esp. */
  uint32_t args[2] = {40, 2};
  saved_esp = g_esp;
  CHECK(sab_call_guest(0x00401000u, 2, args) == 42);
  CHECK(g_esp == saved_esp);
  CHECK(sab_call_guest(0x00401100u, 0, NULL) == 0x2222u);
  CHECK(g_esp == saved_esp);

  /* Callee-saved guest registers survive a host->guest call even if the guest
   * body clobbers them (the host restores its own view). */
  g_ebx = 0x1111u;
  g_esi = 0x2222u;
  g_edi = 0x3333u;
  (void)sab_call_guest(0x00401200u, 0, NULL);
  CHECK(g_ebx == 0x1111u);
  CHECK(g_esi == 0x2222u);
  CHECK(g_edi == 0x3333u);

  uint32_t host_clobber_va = sab_register_host_fn("host_clobber", host_clobber, 0);
  g_ebx = 0xAAAAu;
  g_esi = 0xBBBBu;
  g_edi = 0xCCCCu;
  (void)sab_call_guest(host_clobber_va, 0, NULL);
  CHECK(g_ebx == 0xAAAAu);
  CHECK(g_esi == 0xBBBBu);
  CHECK(g_edi == 0xCCCCu);

  /* Tail jump to an import thunk behaves like the thunk's jmp [IAT]. */
  saved_esp = g_esp;
  sab_push(30);
  sab_push(12);
  sab_push(0xFFFFFFF0u);
  sab_ijump(host_add_va);
  CHECK(g_eax == 42);
  CHECK(g_esp == saved_esp);

  test_expect_signal(call_unknown, SIGABRT);

  puts("call_test: ok");
  return 0;
}
