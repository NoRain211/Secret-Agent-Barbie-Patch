/* Code page, comparison and environment tests. */
#include "test_common.h"

#define NORM_IGNORECASE 0x00000001u
#define LCMAP_LOWERCASE 0x00000100u
#define LCMAP_UPPERCASE 0x00000200u
#define CT_CTYPE1 0x00000001u
#define C1_UPPER 0x0001u
#define C1_LOWER 0x0002u
#define C1_DIGIT 0x0004u
#define C1_SPACE 0x0008u
#define C1_BLANK 0x0040u
#define C1_XDIGIT 0x0080u
#define C1_ALPHA 0x0100u

static void test_multibyte(void) {
  uint32_t src = guest_str("Caf\xe9");
  uint32_t wide = alloc_guest(32, 2);
  SAB_CHECK(sab_test_call(k32("MultiByteToWideChar"), 6, 1252u, 0u, src, 4u, 0u, 0u) ==
            4);
  SAB_CHECK(sab_test_call(k32("MultiByteToWideChar"), 6, 1252u, 0u, src, 4u, wide, 16u) ==
            4);
  SAB_CHECK(sab_rd16(wide + 0) == 'C');
  SAB_CHECK(sab_rd16(wide + 2) == 'a');
  SAB_CHECK(sab_rd16(wide + 4) == 'f');
  SAB_CHECK(sab_rd16(wide + 6) == 0x00E9);

  uint32_t nul = alloc_guest(64, 2);
  SAB_CHECK(sab_test_call(k32("MultiByteToWideChar"), 6, 0u, 0u, src, 0xFFFFFFFFu, nul,
                          32u) == 5);
  SAB_CHECK(sab_rd16(nul + 8) == 0);

  uint32_t euro_src = alloc_guest(2, 1);
  sab_wr8(euro_src, 0x80);
  SAB_CHECK(sab_test_call(k32("MultiByteToWideChar"), 6, 1252u, 0u, euro_src, 1u, wide,
                          16u) == 1);
  SAB_CHECK(sab_rd16(wide) == 0x20AC);

  uint32_t utf8 = alloc_guest(4, 1);
  sab_wr8(utf8, 0xC3);
  sab_wr8(utf8 + 1, 0xA9);
  SAB_CHECK(sab_test_call(k32("MultiByteToWideChar"), 6, 65001u, 0u, utf8, 2u, wide,
                          16u) == 1);
  SAB_CHECK(sab_rd16(wide) == 0x00E9);

  SAB_CHECK(sab_test_call(k32("MultiByteToWideChar"), 6, 1252u, 0u, src, 4u, wide, 2u) ==
            0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 122u);
}

static void test_wide_to_multibyte(void) {
  uint32_t wide = alloc_guest(16, 2);
  sab_wr16(wide + 0, 'C');
  sab_wr16(wide + 2, 'a');
  sab_wr16(wide + 4, 'f');
  sab_wr16(wide + 6, 0x00E9);
  sab_wr16(wide + 8, 0);
  uint32_t out = alloc_guest(16, 1);
  SAB_CHECK(sab_test_call(k32("WideCharToMultiByte"), 8, 1252u, 0u, wide, 0xFFFFFFFFu,
                          0u, 0u, 0u, 0u) == 5);
  SAB_CHECK(sab_test_call(k32("WideCharToMultiByte"), 8, 1252u, 0u, wide, 0xFFFFFFFFu,
                          out, 16u, 0u, 0u) == 5);
  SAB_CHECK(memcmp(SAB_G2H(out), "Caf\xe9", 5) == 0);

  uint32_t unrepresentable = alloc_guest(4, 2);
  sab_wr16(unrepresentable, 0x4E2D);
  sab_wr16(unrepresentable + 2, 0);
  uint32_t used_default = alloc_guest(4, 4);
  sab_wr32(used_default, 0);
  SAB_CHECK(sab_test_call(k32("WideCharToMultiByte"), 8, 1252u, 0u, unrepresentable,
                          1u, out, 8u, 0u, used_default) == 1);
  SAB_CHECK(sab_rd8(out) == '?');
  SAB_CHECK(sab_rd32(used_default) == 1);

  uint32_t euro = alloc_guest(4, 2);
  sab_wr16(euro, 0x20AC);
  SAB_CHECK(sab_test_call(k32("WideCharToMultiByte"), 8, 65001u, 0u, euro, 1u, out, 8u,
                          0u, 0u) == 3);
  SAB_CHECK(sab_rd8(out) == 0xE2);
  SAB_CHECK(sab_rd8(out + 1) == 0x82);
  SAB_CHECK(sab_rd8(out + 2) == 0xAC);

  SAB_CHECK(sab_test_call(k32("WideCharToMultiByte"), 8, 1252u, 0u, wide, 5u, out, 2u,
                          0u, 0u) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 122u);
}

static void test_cp_info(void) {
  uint32_t info = alloc_guest(20, 4);
  SAB_CHECK(sab_test_call(k32("GetCPInfo"), 2, 1252u, info) == 1);
  SAB_CHECK(sab_rd32(info) == 1);
  SAB_CHECK(sab_rd8(info + 4) == '?');
  SAB_CHECK(sab_test_call(k32("GetCPInfo"), 2, 437u, info) == 1);
  SAB_CHECK(sab_rd32(info) == 1);
  SAB_CHECK(sab_test_call(k32("GetCPInfo"), 2, 65001u, info) == 1);
  SAB_CHECK(sab_rd32(info) == 4);
  SAB_CHECK(sab_test_call(k32("GetCPInfo"), 2, 999u, info) == 0);
}

static void test_lcmap(void) {
  uint32_t src = guest_str("AbC");
  uint32_t out = alloc_guest(16, 1);
  SAB_CHECK(sab_test_call(k32("LCMapStringA"), 6, 0u, LCMAP_LOWERCASE, src, 3u, out,
                          16u) == 3);
  SAB_CHECK(memcmp(SAB_G2H(out), "abc", 3) == 0);
  SAB_CHECK(sab_test_call(k32("LCMapStringA"), 6, 0u, LCMAP_UPPERCASE, src, 3u, out,
                          16u) == 3);
  SAB_CHECK(memcmp(SAB_G2H(out), "ABC", 3) == 0);
  SAB_CHECK(sab_test_call(k32("LCMapStringA"), 6, 0u, LCMAP_LOWERCASE, src, 3u, 0u, 0u) ==
            3);
  SAB_CHECK(sab_test_call(k32("LCMapStringA"), 6, 0u, LCMAP_LOWERCASE, src, 3u, out,
                          2u) == 0);

  uint32_t wsrc = alloc_guest(8, 2);
  sab_wr16(wsrc, 'A');
  sab_wr16(wsrc + 2, 'b');
  sab_wr16(wsrc + 4, 'C');
  uint32_t wout = alloc_guest(8, 2);
  SAB_CHECK(sab_test_call(k32("LCMapStringW"), 6, 0u, LCMAP_LOWERCASE, wsrc, 3u, wout,
                          3u) == 3);
  SAB_CHECK(sab_rd16(wout) == 'a');
  SAB_CHECK(sab_rd16(wout + 2) == 'b');
  SAB_CHECK(sab_rd16(wout + 4) == 'c');
}

static void test_compare(void) {
  uint32_t a = guest_str("abc");
  uint32_t b = guest_str("ABC");
  SAB_CHECK(sab_test_call(k32("CompareStringA"), 6, 0u, 0u, a, 3u, b, 3u) == 3);
  SAB_CHECK(sab_test_call(k32("CompareStringA"), 6, 0u, NORM_IGNORECASE, a, 3u, b, 3u) ==
            2);
  SAB_CHECK(sab_test_call(k32("CompareStringA"), 6, 0u, 0u, a, 3u, guest_str("abd"), 3u) ==
            1);
  SAB_CHECK(sab_test_call(k32("CompareStringA"), 6, 0u, 0u, a, 0u, a, 0u) == 2);

  uint32_t wa = alloc_guest(8, 2);
  uint32_t wb = alloc_guest(8, 2);
  sab_wr16(wa, 'a');
  sab_wr16(wa + 2, 'b');
  sab_wr16(wa + 4, 'c');
  sab_wr16(wb, 'A');
  sab_wr16(wb + 2, 'B');
  sab_wr16(wb + 4, 'C');
  SAB_CHECK(sab_test_call(k32("CompareStringW"), 6, 0u, 0u, wa, 3u, wb, 3u) == 3);
  SAB_CHECK(sab_test_call(k32("CompareStringW"), 6, 0u, NORM_IGNORECASE, wa, 3u, wb, 3u) ==
            2);
}

static void test_string_type(void) {
  uint32_t src = guest_str("A1 ");
  uint32_t types = alloc_guest(16, 2);
  SAB_CHECK(sab_test_call(k32("GetStringTypeA"), 5, 0u, CT_CTYPE1, src, 3u, types) == 1);
  SAB_CHECK((sab_rd16(types) & (C1_ALPHA | C1_UPPER)) == (C1_ALPHA | C1_UPPER));
  SAB_CHECK((sab_rd16(types + 2) & (C1_DIGIT | C1_XDIGIT)) == (C1_DIGIT | C1_XDIGIT));
  SAB_CHECK((sab_rd16(types + 4) & (C1_SPACE | C1_BLANK)) == (C1_SPACE | C1_BLANK));

  uint32_t wsrc = alloc_guest(8, 2);
  sab_wr16(wsrc, 'a');
  sab_wr16(wsrc + 2, '7');
  sab_wr16(wsrc + 4, 0);
  SAB_CHECK(sab_test_call(k32("GetStringTypeW"), 5, 0u, CT_CTYPE1, wsrc, 2u, types) == 1);
  SAB_CHECK((sab_rd16(types) & (C1_ALPHA | C1_LOWER)) == (C1_ALPHA | C1_LOWER));
  SAB_CHECK((sab_rd16(types + 2) & C1_DIGIT) == C1_DIGIT);
}

static void test_environment(void) {
  SAB_CHECK(sab_test_call(k32("SetEnvironmentVariableA"), 2,
                          guest_str("SAB_TEST_VAR"), guest_str("value123")) == 1);
  SAB_CHECK(sab_test_call(k32("GetEnvironmentVariableA"), 3,
                          guest_str("SAB_TEST_VAR"), 0u, 0u) == 9);
  uint32_t buf = alloc_guest(32, 1);
  SAB_CHECK(sab_test_call(k32("GetEnvironmentVariableA"), 3,
                          guest_str("sab_test_var"), buf, 32u) == 8);
  SAB_CHECK(strcmp(guest_cstr(buf), "value123") == 0);
  SAB_CHECK(sab_test_call(k32("GetEnvironmentVariableA"), 3,
                          guest_str("SAB_NOT_SET"), buf, 32u) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 203u);

  uint32_t block = sab_test_call(k32("GetEnvironmentStrings"), 0);
  SAB_CHECK(block != 0);
  bool found = false;
  for (uint32_t p = block; sab_rd8(p) != 0;) {
    const char* entry = guest_cstr(p);
    if (strcmp(entry, "SAB_TEST_VAR=value123") == 0) found = true;
    p += (uint32_t)strlen(entry) + 1;
  }
  SAB_CHECK(found);
  SAB_CHECK(sab_test_call(k32("FreeEnvironmentStringsA"), 1, block) == 1);

  uint32_t wblock = sab_test_call(k32("GetEnvironmentStringsW"), 0);
  SAB_CHECK(wblock != 0);
  SAB_CHECK(sab_test_call(k32("FreeEnvironmentStringsW"), 1, wblock) == 1);

  SAB_CHECK(sab_test_call(k32("SetEnvironmentVariableA"), 2,
                          guest_str("SAB_TEST_VAR"), 0u) == 1);
  SAB_CHECK(sab_test_call(k32("GetEnvironmentVariableA"), 3,
                          guest_str("SAB_TEST_VAR"), buf, 32u) == 0);
}

int main(void) {
  test_init();
  test_multibyte();
  test_wide_to_multibyte();
  test_cp_info();
  test_lcmap();
  test_compare();
  test_string_type();
  test_environment();
  return 0;
}
