/* PE loader against a real MinGW-built PE32.  Skips (exit 77) when the
 * i686-w64-mingw32-gcc cross compiler is not installed. */
#include "test_common.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static void test_gettick(void) { g_eax = 0x5555; }

int main(void) {
  if (system("i686-w64-mingw32-gcc --version >/dev/null 2>&1") != 0) {
    fprintf(stderr, "pe_mingw_test: i686-w64-mingw32-gcc not found; skipping\n");
    return 77;
  }
  test_core_init();

  static const struct sab_export exports[] = {
      {"KERNEL32.DLL", "GetTickCount", 0, test_gettick, 0},
  };
  sab_register_exports(exports, 1);

  char* dir = test_make_temp_dir();
  char source[4096];
  char exe[4096];
  snprintf(source, sizeof(source), "%s/tiny.c", dir);
  snprintf(exe, sizeof(exe), "%s/tiny.exe", dir);

  FILE* f = fopen(source, "w");
  CHECK(f != NULL);
  fputs("#include <windows.h>\n"
        "volatile unsigned int sab_probe_value = 0x12345678u;\n"
        "int main(void) { return (int)(GetTickCount() + sab_probe_value); }\n",
        f);
  fclose(f);

  char command[16384];
  snprintf(command, sizeof(command),
           "i686-w64-mingw32-gcc -O0 -o '%s' '%s' -Wl,--image-base,0x400000 -lkernel32 >/dev/null 2>&1",
           exe, source);
  CHECK(system(command) == 0);

  char error[512];
  CHECK(sab_core_load_image_file(exe, error, sizeof(error)));
  CHECK(sab_core_image_base() == 0x00400000u);
  CHECK(sab_core_image_size() != 0);
  CHECK(sab_core_section_count() > 0);
  CHECK(sab_rd8(0x00400000) == 'M');
  CHECK(sab_core_bind_imports());

  const struct sab_core_import* tick = NULL;
  size_t unbound = 0;
  for (size_t i = 0; i < sab_core_import_count(); ++i) {
    const struct sab_core_import* imp = sab_core_import_at(i);
    if (!imp->bound) ++unbound;
    if (imp->name != NULL && strcasecmp(imp->name, "GetTickCount") == 0 &&
        strcasecmp(imp->dll, "KERNEL32.DLL") == 0) {
      tick = imp;
    }
  }
  CHECK(tick != NULL);
  CHECK(tick->bound);
  CHECK(sab_rd32(tick->slot_va) == tick->bound_va);
  CHECK(sab_call_guest(tick->bound_va, 0, NULL) == 0x5555);
  CHECK(unbound > 0); /* the generated test binary imports CRT functions too */

  unlink(exe);
  unlink(source);
  rmdir(dir);
  free(dir);
  puts("pe_mingw_test: ok");
  return 0;
}
