/* Checks the bridge calling convention the fake core implements. */
#include "sab/testsupport.h"

static void bridge_add(void) { g_eax = ARG(0) + ARG(1); }       /* stdcall, 8 bytes */
static void method_get(void) { g_eax = sab_rd32(ARG(0) + 4) + ARG(1); } /* this + 1 arg */

int main(void) {
  sab_test_init();
  static const struct sab_export exports[] = {
      {"TEST.DLL", "Add", 0, bridge_add, 8},
      {"TEST.DLL", NULL, 7, bridge_add, 8},
  };
  sab_register_exports(exports, 2);
  uint32_t add = sab_lookup_export("test.dll", "Add", 0);
  SAB_CHECK(add != 0 && add == sab_lookup_export("TEST.DLL", "Add", 0));
  SAB_CHECK(sab_lookup_export("TEST.DLL", NULL, 7) != 0);
  SAB_CHECK(sab_lookup_export("TEST.DLL", "Missing", 0) == 0);

  uint32_t esp = g_esp;
  SAB_CHECK(sab_test_call(add, 2, 40u, 2u) == 42u);
  SAB_CHECK(g_esp == esp);

  static const struct sab_com_method methods[] = {{"Get", method_get, 8}};
  uint32_t object = sab_com_new(methods, 1, 4);
  sab_wr32(object + 4, 100);
  SAB_CHECK(sab_test_com_call(object, 0, 1, 5u) == 105u);

  uint32_t s = sab_guest_strdup("hello");
  SAB_CHECK(strcmp((const char*)SAB_G2H(s), "hello") == 0);
  return 0;
}
