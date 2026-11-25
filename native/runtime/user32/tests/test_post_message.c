/* sab_post_guest_message (gfx.h) delivers through PeekMessageA. */
#include "sab/testsupport.h"
#include "win32.h"

int main(void) {
  sab_test_init();
  sab_register_user32();
  sab_post_guest_message(0x1234u, 0x3B9u /* MM_MCINOTIFY */, 1u, 7u);
  uint32_t msg_va = sab_guest_alloc(28, 4);
  uint32_t peek = sab_lookup_export("USER32.DLL", "PeekMessageA", 0);
  SAB_CHECK(sab_test_call(peek, 5, msg_va, 0u, 0u, 0u, 1u /* PM_REMOVE */) == 1);
  SAB_CHECK(sab_rd32(msg_va + 0) == 0x1234u);
  SAB_CHECK(sab_rd32(msg_va + 4) == 0x3B9u);
  SAB_CHECK(sab_rd32(msg_va + 8) == 1u);
  SAB_CHECK(sab_rd32(msg_va + 12) == 7u);
  SAB_CHECK(sab_test_call(peek, 5, msg_va, 0u, 0u, 0u, 1u) == 0);
  return 0;
}
