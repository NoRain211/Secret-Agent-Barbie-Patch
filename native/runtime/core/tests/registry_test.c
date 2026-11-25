/* Export/host-function registry and COM object construction. */
#include "test_common.h"

#include <string.h>

static int g_add_calls;

static void add_bridge(void) {
  ++g_add_calls;
  g_eax = ARG(0) + ARG(1);
}

static void ordinal_bridge(void) { g_eax = 0x0BADF00Du; }

static void method_get(void) {
  g_eax = sab_rd32(ARG(0) + 4) + ARG(1);
}

int main(void) {
  test_core_init();

  static const struct sab_export exports[] = {
      {"TEST.DLL", "Add", 0, add_bridge, 8},
      {"TEST.DLL", "OrdinalOnly", 0, ordinal_bridge, 0},
      {"TEST.DLL", NULL, 7, ordinal_bridge, 0},
  };
  sab_register_exports(exports, 3);

  uint32_t add = sab_lookup_export("test.dll", "Add", 0);
  CHECK(add != 0);
  CHECK(add == sab_lookup_export("TEST.DLL", "Add", 0));
  CHECK(add == sab_lookup_export("TeSt.DlL", "Add", 0));
  CHECK(sab_lookup_export("TEST.DLL", "Missing", 0) == 0);
  CHECK(sab_lookup_export("OTHER.DLL", "Add", 0) == 0);
  CHECK(sab_lookup_export(NULL, "Add", 0) == 0);

  uint32_t ord = sab_lookup_export("test.dll", NULL, 7);
  CHECK(ord != 0);
  CHECK(ord == sab_lookup_export("TEST.DLL", NULL, 7));
  CHECK(sab_lookup_export("TEST.DLL", NULL, 8) == 0);

  CHECK(sab_lookup_export("TEST.DLL", "OrdinalOnly", 0) != 0);
  CHECK(sab_core_host_fn_count() >= 3);
  CHECK(sab_core_host_fn_name(add) != NULL);
  CHECK(strcmp(sab_core_host_fn_name(add), "TEST.DLL!Add") == 0);

  uint32_t esp = g_esp;
  uint32_t args[2] = {40, 2};
  CHECK(sab_call_guest(add, 2, args) == 42);
  CHECK(g_esp == esp);
  CHECK(g_add_calls == 1);

  /* COM: object[0] is a vtable of synthetic host-function VAs. */
  static const struct sab_com_method methods[] = {{"Get", method_get, 8}};
  uint32_t object = sab_com_new(methods, 1, 8);
  CHECK(object != 0);
  uint32_t vtable = sab_rd32(object);
  CHECK(vtable != 0);
  uint32_t method = sab_rd32(vtable);
  CHECK(method != 0);
  sab_wr32(object + 4, 100);
  uint32_t com_args[2] = {object, 5};
  CHECK(sab_call_guest(method, 2, com_args) == 105);

  uint32_t empty = sab_com_new(NULL, 0, 8);
  CHECK(empty != 0);
  CHECK(sab_rd32(empty) != 0);

  puts("registry_test: ok");
  return 0;
}
