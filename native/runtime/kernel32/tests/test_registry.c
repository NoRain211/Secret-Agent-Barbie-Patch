/* ADVAPI32 registry tests. */
#include "test_common.h"

#define HKEY_CURRENT_USER 0x80000001u
#define HKEY_LOCAL_MACHINE 0x80000002u
#define KEY_READ 0x20019u
#define REG_SZ 1u
#define REG_DWORD 4u
#define ERROR_SUCCESS 0u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_MORE_DATA 234u
#define ERROR_INVALID_HANDLE 6u
#define ERROR_INVALID_PARAMETER 87u

static void query_string(const char* value, const char* expected) {
  uint32_t key_va = alloc_guest(4, 4);
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5,
                          HKEY_LOCAL_MACHINE,
                          guest_str("SOFTWARE\\Gigawatt Studios\\SecretAgent\\1.0\\"),
                          0u, KEY_READ, key_va) == ERROR_SUCCESS);
  uint32_t handle = sab_rd32(key_va);
  SAB_CHECK(handle != 0);

  uint32_t type = alloc_guest(4, 4);
  uint32_t size = alloc_guest(4, 4);
  sab_wr32(size, 0);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, handle, guest_str(value), 0u,
                          type, 0u, size) == ERROR_SUCCESS);
  SAB_CHECK(sab_rd32(type) == REG_SZ);
  SAB_CHECK(sab_rd32(size) == strlen(expected) + 1);

  uint32_t buf = alloc_guest(sab_rd32(size), 1);
  uint32_t capacity = sab_rd32(size);
  sab_wr32(size, capacity);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, handle, guest_str(value), 0u,
                          type, buf, size) == ERROR_SUCCESS);
  SAB_CHECK(strcmp(guest_cstr(buf), expected) == 0);

  SAB_CHECK(sab_test_call(advapi("RegCloseKey"), 1, handle) == ERROR_SUCCESS);
  SAB_CHECK(sab_test_call(advapi("RegCloseKey"), 1, handle) == ERROR_INVALID_HANDLE);
}

static void test_registry(void) {
  uint32_t key_va = alloc_guest(4, 4);
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5, HKEY_LOCAL_MACHINE,
                          guest_str("SOFTWARE\\Gigawatt Studios\\SecretAgent\\1.0"),
                          0u, KEY_READ, key_va) == ERROR_SUCCESS);
  uint32_t key = sab_rd32(key_va);
  SAB_CHECK(key != 0);

  /* Probe sizes with a NULL data pointer. */
  uint32_t type = alloc_guest(4, 4);
  uint32_t size = alloc_guest(4, 4);
  sab_wr32(size, 0);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, key, guest_str("CDROM"), 0u,
                          type, 0u, size) == ERROR_SUCCESS);
  SAB_CHECK(sab_rd32(type) == REG_SZ);
  SAB_CHECK(sab_rd32(size) == strlen("D:\\SecretAgent\\") + 1);

  /* Too-small buffer must report ERROR_MORE_DATA and the needed size. */
  uint32_t small = alloc_guest(4, 4);
  uint32_t small_size = alloc_guest(4, 4);
  sab_wr32(small_size, 4);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, key, guest_str("CDROM"), 0u,
                          type, small, small_size) == ERROR_MORE_DATA);
  SAB_CHECK(sab_rd32(small_size) == strlen("D:\\SecretAgent\\") + 1);

  /* SETUP is a DWORD. */
  uint32_t dw = alloc_guest(4, 4);
  sab_wr32(size, 0);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, key, guest_str("SETUP"), 0u,
                          type, 0u, size) == ERROR_SUCCESS);
  SAB_CHECK(sab_rd32(type) == REG_DWORD);
  SAB_CHECK(sab_rd32(size) == 4);
  sab_wr32(size, 4);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, key, guest_str("SETUP"), 0u,
                          type, dw, size) == ERROR_SUCCESS);
  SAB_CHECK(sab_rd32(dw) == 3);

  /* Unknown value. */
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, key, guest_str("NotAValue"),
                          0u, 0u, 0u, 0u) == ERROR_FILE_NOT_FOUND);

  /* Relative subkey open from the SecretAgent key. */
  uint32_t parent_va = alloc_guest(4, 4);
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5, HKEY_LOCAL_MACHINE,
                          guest_str("SOFTWARE\\Gigawatt Studios\\SecretAgent"), 0u,
                          KEY_READ, parent_va) == ERROR_SUCCESS);
  uint32_t parent = sab_rd32(parent_va);
  SAB_CHECK(parent != 0);
  uint32_t child_va = alloc_guest(4, 4);
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5, parent, guest_str("1.0"), 0u,
                          KEY_READ, child_va) == ERROR_SUCCESS);
  uint32_t child = sab_rd32(child_va);
  SAB_CHECK(child != 0);
  SAB_CHECK(sab_test_call(advapi("RegCloseKey"), 1, child) == ERROR_SUCCESS);
  SAB_CHECK(sab_test_call(advapi("RegCloseKey"), 1, parent) == ERROR_SUCCESS);

  /* Unknown keys and HKCU. */
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5, HKEY_LOCAL_MACHINE,
                          guest_str("SOFTWARE\\Nobody\\Nothing"), 0u, KEY_READ,
                          key_va) == ERROR_FILE_NOT_FOUND);
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5, HKEY_CURRENT_USER,
                          guest_str("SOFTWARE\\Gigawatt Studios\\SecretAgent\\1.0"),
                          0u, KEY_READ, key_va) == ERROR_SUCCESS);
  SAB_CHECK(sab_test_call(advapi("RegCloseKey"), 1, sab_rd32(key_va)) == ERROR_SUCCESS);

  /* NULL output pointer and invalid handle. */
  SAB_CHECK(sab_test_call(advapi("RegOpenKeyExA"), 5, HKEY_LOCAL_MACHINE,
                          guest_str("SOFTWARE\\Gigawatt Studios\\SecretAgent"), 0u,
                          KEY_READ, 0u) == ERROR_INVALID_PARAMETER);
  SAB_CHECK(sab_test_call(advapi("RegQueryValueExA"), 6, 0xDEAD9999u,
                          guest_str("CDROM"), 0u, 0u, 0u, 0u) == ERROR_INVALID_HANDLE);

  SAB_CHECK(sab_test_call(advapi("RegCloseKey"), 1, key) == ERROR_SUCCESS);

  query_string("LANGUAGE", "ENG");
  query_string("Publisher", "Gigawatt Studios");
  query_string("PATH", "C:\\SecretAgent\\");
  query_string("VERSION", "1.00.00");
}

int main(void) {
  test_init();
  test_registry();
  return 0;
}
