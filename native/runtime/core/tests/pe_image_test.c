/* PE32 loader: hand-built image with a tiny .data section, zero-fill, ASCII
 * imports (one bound, one missing) and IAT binding. */
#include "test_common.h"

#include <string.h>
#include <strings.h>

static void wr16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
static void wr32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

static void build_pe(uint8_t* image, size_t size) {
  memset(image, 0, size);
  image[0] = 'M';
  image[1] = 'Z';
  wr32(image + 0x3c, 0x80);
  memcpy(image + 0x80, "PE\0\0", 4);
  wr16(image + 0x84, 0x014c); /* i386 */
  wr16(image + 0x86, 2);      /* sections */
  wr16(image + 0x94, 0x00e0); /* optional header size */
  wr16(image + 0x96, 0x0102);

  uint8_t* opt = image + 0x98;
  wr16(opt + 0, 0x010b);
  wr32(opt + 4, 0x200);          /* SizeOfCode */
  wr32(opt + 8, 0x200);          /* SizeOfInitializedData */
  wr32(opt + 16, 0x1000);        /* AddressOfEntryPoint */
  wr32(opt + 20, 0x1000);        /* BaseOfCode */
  wr32(opt + 24, 0x2000);        /* BaseOfData */
  wr32(opt + 28, 0x00400000);    /* ImageBase */
  wr32(opt + 32, 0x1000);        /* SectionAlignment */
  wr32(opt + 36, 0x200);         /* FileAlignment */
  wr32(opt + 56, 0x3000);        /* SizeOfImage */
  wr32(opt + 60, 0x200);         /* SizeOfHeaders */
  wr16(opt + 68, 2);             /* Subsystem: GUI */
  wr32(opt + 72, 0x100000);
  wr32(opt + 76, 0x1000);
  wr32(opt + 80, 0x100000);
  wr32(opt + 84, 0x1000);
  wr32(opt + 92, 16);            /* NumberOfRvaAndSizes */
  wr32(opt + 96 + 1 * 8, 0x2000); /* import directory RVA */
  wr32(opt + 96 + 1 * 8 + 4, 0x100);
  wr32(opt + 96 + 12 * 8, 0x2050); /* IAT RVA */
  wr32(opt + 96 + 12 * 8 + 4, 8);

  uint8_t* sh = image + 0x178;
  memcpy(sh + 0, ".text", 5);
  wr32(sh + 8, 0x10);
  wr32(sh + 12, 0x1000);
  wr32(sh + 16, 0x10);
  wr32(sh + 20, 0x200);
  wr32(sh + 36, 0x60000020);
  sh += 40;
  memcpy(sh + 0, ".data", 5);
  wr32(sh + 8, 0x1000);
  wr32(sh + 12, 0x2000);
  wr32(sh + 16, 0x200);
  wr32(sh + 20, 0x400);
  wr32(sh + 36, 0xc0000040);

  image[0x200] = 0xc3; /* ret */
  uint8_t* data = image + 0x400; /* RVA 0x2000 */
  wr32(data + 0x00, 0x2090);     /* OriginalFirstThunk */
  wr32(data + 0x0c, 0x2040);     /* DLL name RVA */
  wr32(data + 0x10, 0x2050);     /* FirstThunk (IAT) */
  memcpy(data + 0x40, "KERNEL32.dll", 13);
  wr32(data + 0x50, 0x2060); /* IAT[0] initial value */
  wr32(data + 0x54, 0x2080);
  wr16(data + 0x60, 0); /* hint */
  memcpy(data + 0x62, "GetTickCount", 13);
  wr16(data + 0x80, 0);
  memcpy(data + 0x82, "MissingThing", 13);
  wr32(data + 0x90, 0x2060); /* OFT names */
  wr32(data + 0x94, 0x2080);
}

static int g_tick_calls;
static void test_gettick(void) {
  ++g_tick_calls;
  g_eax = 0x1234;
}

int main(void) {
  test_core_init();

  static const struct sab_export exports[] = {
      {"KERNEL32.DLL", "GetTickCount", 0, test_gettick, 0},
  };
  sab_register_exports(exports, 1);

  uint8_t image[0x1000];
  build_pe(image, sizeof(image));
  char error[256];
  CHECK(sab_core_load_image(image, sizeof(image), "synthetic.exe", error,
                            sizeof(error)));
  CHECK(sab_core_image_base() == 0x00400000u);
  CHECK(sab_core_image_size() == 0x3000u);
  CHECK(sab_core_entry_va() == 0x00401000u);
  CHECK(sab_core_text_base() == 0x00401000u);
  CHECK(sab_core_text_size() == 0x10u);
  CHECK(sab_core_section_count() == 2);
  CHECK(strcmp(sab_core_section_at(0)->name, ".text") == 0);
  CHECK(strcmp(sab_core_section_at(1)->name, ".data") == 0);
  CHECK(sab_core_va_is_code(0x00401000u));
  CHECK(!sab_core_va_is_code(0x00402000u));

  CHECK(sab_rd8(0x00400000) == 'M');
  CHECK(sab_rd8(0x00400001) == 'Z');
  CHECK(sab_rd8(0x00401000) == 0xc3);
  CHECK(sab_rd8(0x00402000) == 0x90); /* raw .data */
  CHECK(sab_rd8(0x00402200) == 0x00); /* zero-fill beyond .data raw size */
  CHECK(sab_rd8(0x00402fff) == 0x00);
  sab_wr32(0x00402100, 0x5aa55aa5u); /* .data is mapped writable */
  CHECK(sab_rd32(0x00402100) == 0x5aa55aa5u);

  CHECK(sab_core_bind_imports());
  CHECK(sab_core_import_count() == 2);
  const struct sab_core_import* first = sab_core_import_at(0);
  const struct sab_core_import* second = sab_core_import_at(1);
  CHECK(first != NULL && second != NULL);
  CHECK(strcasecmp(first->dll, "KERNEL32.DLL") == 0);
  CHECK(first->name != NULL && strcmp(first->name, "GetTickCount") == 0);
  CHECK(first->bound);
  CHECK(sab_rd32(first->slot_va) == first->bound_va);
  CHECK(first->bound_va == sab_lookup_export("KERNEL32.dll", "GetTickCount", 0));

  CHECK(second->name != NULL && strcmp(second->name, "MissingThing") == 0);
  CHECK(!second->bound);
  CHECK(second->bound_va != 0);
  CHECK(sab_rd32(second->slot_va) == second->bound_va);

  uint32_t esp = g_esp;
  CHECK(sab_call_guest(first->bound_va, 0, NULL) == 0x1234);
  CHECK(g_tick_calls == 1);
  CHECK(g_esp == esp);
  CHECK(sab_call_guest(second->bound_va, 0, NULL) == 0);
  CHECK(g_esp == esp);

  /* Validation failures leave the already-loaded image alone. */
  uint8_t bad[0x1000];
  memcpy(bad, image, sizeof(bad));
  wr16(bad + 0x84, 0x8664);
  CHECK(!sab_core_load_image(bad, sizeof(bad), "bad-machine.exe", error,
                             sizeof(error)));
  CHECK(strstr(error, "i386") != NULL);
  CHECK(sab_core_image_base() == 0x00400000u);

  memcpy(bad, image, sizeof(bad));
  wr32(bad + 0x98 + 28, 0x10000000);
  CHECK(!sab_core_load_image(bad, sizeof(bad), "bad-base.exe", error,
                             sizeof(error)));
  CHECK(strstr(error, "image base") != NULL);

  CHECK(!sab_core_load_image_file("/nonexistent/SecretAgent.exe", error,
                                  sizeof(error)));

  puts("pe_image_test: ok");
  return 0;
}
