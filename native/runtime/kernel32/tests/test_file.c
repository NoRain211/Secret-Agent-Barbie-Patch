/* File, directory, drive and memory-mapped-file tests. */
#include "test_common.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define INVALID_HANDLE_VALUE 0xFFFFFFFFu
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define FILE_MAP_READ 0x0004u
#define FILE_MAP_WRITE 0x0002u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u

static char g_dir[PATH_MAX];

static uint32_t open_file(const char* path, uint32_t access, uint32_t disposition) {
  return sab_test_call(k32("CreateFileA"), 7, guest_str(path), access, 0u, 0u,
                       disposition, 0u, 0u);
}

static void join_path(char* out, size_t cap, const char* rel) {
  size_t a = strlen(g_dir);
  size_t b = strlen(rel);
  SAB_CHECK(a + b + 2 <= cap);
  memcpy(out, g_dir, a);
  out[a] = '/';
  memcpy(out + a + 1, rel, b + 1);
}

static void test_files(void) {
  char tmpl[] = "/tmp/sab_k32_file_XXXXXX";
  SAB_CHECK(mkdtemp(tmpl) != NULL);
  snprintf(g_dir, sizeof(g_dir), "%s", tmpl);
  sab_kernel32_set_game_dir(g_dir);

  SAB_CHECK(sab_test_call(k32("CreateDirectoryA"), 2, guest_str("C:\\SecretAgent\\Pak"),
                          0u) == 1);
  SAB_CHECK(sab_test_call(k32("CreateDirectoryA"), 2, guest_str("C:\\SecretAgent\\Pak"),
                          0u) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 183u);

  uint32_t h = open_file("C:\\SecretAgent\\Data.pak", GENERIC_WRITE, CREATE_ALWAYS);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  uint32_t written = alloc_guest(4, 4);
  SAB_CHECK(sab_test_call(k32("WriteFile"), 5, h, guest_str("hello world"), 11u,
                          written, 0u) == 1);
  SAB_CHECK(sab_rd32(written) == 11);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);

  /* Case-insensitive lookup of the same file. */
  h = open_file("c:\\sEcReTaGeNt\\dAtA.PAK", GENERIC_READ, OPEN_EXISTING);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  uint32_t buf = alloc_guest(32, 4);
  uint32_t got = alloc_guest(4, 4);
  SAB_CHECK(sab_test_call(k32("ReadFile"), 5, h, buf, 11u, got, 0u) == 1);
  SAB_CHECK(sab_rd32(got) == 11);
  SAB_CHECK(memcmp(SAB_G2H(buf), "hello world", 11) == 0);

  uint32_t size = sab_test_call(k32("GetFileSize"), 2, h, 0u);
  SAB_CHECK(size == 11);

  uint32_t info = alloc_guest(52, 4);
  SAB_CHECK(sab_test_call(k32("GetFileInformationByHandle"), 2, h, info) == 1);
  SAB_CHECK(sab_rd32(info + 36) == 11);
  SAB_CHECK((sab_rd32(info) & 0x10u) == 0);

  SAB_CHECK(sab_test_call(k32("SetFilePointer"), 4, h, 6u, 0u, 0u) == 6);
  SAB_CHECK(sab_test_call(k32("ReadFile"), 5, h, buf, 5u, got, 0u) == 1);
  SAB_CHECK(sab_rd32(got) == 5);
  SAB_CHECK(memcmp(SAB_G2H(buf), "world", 5) == 0);

  /* Read-only mapping of the file. */
  uint32_t mapping = sab_test_call(k32("CreateFileMappingA"), 6, h, 0u, PAGE_READONLY,
                                   0u, 0u, 0u);
  SAB_CHECK(mapping != 0);
  uint32_t view = sab_test_call(k32("MapViewOfFile"), 5, mapping, FILE_MAP_READ, 0u, 0u,
                                0u);
  SAB_CHECK(view >= 0x40000000u && view < 0x50000000u);
  SAB_CHECK(memcmp(SAB_G2H(view), "hello world", 11) == 0);
  uint32_t view2 = sab_test_call(k32("MapViewOfFile"), 5, mapping, FILE_MAP_READ, 0u, 6u,
                                 5u);
  SAB_CHECK(view2 != 0);
  SAB_CHECK(memcmp(SAB_G2H(view2), "world", 5) == 0);
  SAB_CHECK(sab_test_call(k32("UnmapViewOfFile"), 1, view2) == 1);
  SAB_CHECK(sab_test_call(k32("UnmapViewOfFile"), 1, view) == 1);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, mapping) == 1);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);

  /* Write through a writable mapping. */
  h = open_file("C:\\SecretAgent\\Data.pak", GENERIC_READ | GENERIC_WRITE,
                OPEN_EXISTING);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  mapping = sab_test_call(k32("CreateFileMappingA"), 6, h, 0u, PAGE_READWRITE, 0u, 0u,
                          0u);
  SAB_CHECK(mapping != 0);
  view = sab_test_call(k32("MapViewOfFile"), 5, mapping, FILE_MAP_WRITE, 0u, 0u, 0u);
  SAB_CHECK(view != 0);
  memcpy(SAB_G2H(view), "HELLO WORLD", 11);
  /* Views own a duplicate of the file descriptor, so closing the mapping
   * handle before unmapping must still write the data back. */
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, mapping) == 1);
  SAB_CHECK(sab_test_call(k32("UnmapViewOfFile"), 1, view) == 1);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);

  h = open_file("D:\\Data.pak", GENERIC_READ, OPEN_EXISTING);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("ReadFile"), 5, h, buf, 11u, got, 0u) == 1);
  SAB_CHECK(memcmp(SAB_G2H(buf), "HELLO WORLD", 11) == 0);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);
  h = open_file("D:\\SecretAgent\\Data.pak", GENERIC_READ, OPEN_EXISTING);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);

  /* Truncate to six bytes and verify the new size. */
  h = open_file("C:\\SecretAgent\\Data.pak", GENERIC_READ | GENERIC_WRITE,
                OPEN_EXISTING);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("SetFilePointer"), 4, h, 6u, 0u, 0u) == 6);
  SAB_CHECK(sab_test_call(k32("SetEndOfFile"), 1, h) == 1);
  SAB_CHECK(sab_test_call(k32("GetFileSize"), 2, h, 0u) == 6);
  SAB_CHECK(sab_test_call(k32("FlushFileBuffers"), 1, h) == 1);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);

  SAB_CHECK(sab_test_call(k32("GetFileAttributesA"), 1,
                          guest_str("C:\\SecretAgent\\DATA.pak")) == 0x20u);
  SAB_CHECK(sab_test_call(k32("GetFileAttributesA"), 1,
                          guest_str("C:\\SecretAgent\\missing.pak")) ==
            INVALID_FILE_ATTRIBUTES);
  SAB_CHECK(sab_test_call(k32("GetFileAttributesA"), 1,
                          guest_str("C:\\SecretAgent\\Pak")) == 0x10u);

  /* FindFirstFileA, exact and wildcard. */
  uint32_t find_data = alloc_guest(320, 4);
  uint32_t find = sab_test_call(k32("FindFirstFileA"), 2,
                                guest_str("C:\\SecretAgent\\*.pak"), find_data);
  SAB_CHECK(find != INVALID_HANDLE_VALUE);
  SAB_CHECK(strcmp(guest_cstr(find_data + 44), "Data.pak") == 0);
  SAB_CHECK(sab_rd32(find_data + 32) == 6);
  SAB_CHECK(sab_test_call(k32("FindClose"), 1, find) == 1);

  find = sab_test_call(k32("FindFirstFileA"), 2,
                       guest_str("C:\\SECRETAGENT\\data.PAK"), find_data);
  SAB_CHECK(find != INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("FindClose"), 1, find) == 1);

  find = sab_test_call(k32("FindFirstFileA"), 2,
                       guest_str("C:\\SecretAgent\\*.nope"), find_data);
  SAB_CHECK(find == INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 2u);

  /* Escaping the game directory is refused. */
  h = open_file("C:\\SecretAgent\\..\\..\\escape.txt", GENERIC_WRITE, CREATE_ALWAYS);
  SAB_CHECK(h == INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 5u);

  /* Relative path after changing directory. */
  SAB_CHECK(sab_test_call(k32("SetCurrentDirectoryA"), 1,
                          guest_str("D:\\SecretAgent\\Pak")) == 1);
  uint32_t cwd = alloc_guest(260, 1);
  uint32_t cwd_len = sab_test_call(k32("GetCurrentDirectoryA"), 2, 260u, cwd);
  SAB_CHECK(cwd_len == strlen("C:\\SecretAgent\\Pak"));
  SAB_CHECK(strcmp(guest_cstr(cwd), "C:\\SecretAgent\\Pak") == 0);
  h = open_file("relative.txt", GENERIC_WRITE, CREATE_ALWAYS);
  SAB_CHECK(h != INVALID_HANDLE_VALUE);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, h) == 1);
  SAB_CHECK(sab_test_call(k32("GetFileAttributesA"), 1,
                          guest_str("C:\\SecretAgent\\Pak\\relative.txt")) == 0x20u);
  SAB_CHECK(sab_test_call(k32("SetCurrentDirectoryA"), 1,
                          guest_str("C:\\SecretAgent")) == 1);
  SAB_CHECK(sab_test_call(k32("SetCurrentDirectoryA"), 1,
                          guest_str("C:\\SecretAgent\\Data.pak")) == 0);

  /* Drive information. */
  SAB_CHECK(sab_test_call(k32("GetLogicalDrives"), 0) == 0x0Cu);
  SAB_CHECK(sab_test_call(k32("GetDriveTypeA"), 1, guest_str("C:\\")) == 3u);
  SAB_CHECK(sab_test_call(k32("GetDriveTypeA"), 1, guest_str("D:\\")) == 5u);
  SAB_CHECK(sab_test_call(k32("GetDriveTypeA"), 1, guest_str("E:\\")) == 1u);

  uint32_t label = alloc_guest(32, 1);
  uint32_t serial = alloc_guest(4, 4);
  uint32_t max_comp = alloc_guest(4, 4);
  uint32_t fs_flags = alloc_guest(4, 4);
  uint32_t fs_name = alloc_guest(16, 1);
  SAB_CHECK(sab_test_call(k32("GetVolumeInformationA"), 8, guest_str("D:\\"), label,
                          32u, serial, max_comp, fs_flags, fs_name, 16u) == 1);
  SAB_CHECK(strcmp(guest_cstr(label), "SecretAgent") == 0);
  SAB_CHECK(sab_rd32(serial) == 0x5A5A5A5Au);
  SAB_CHECK(sab_rd32(max_comp) == 255);
  SAB_CHECK(strcmp(guest_cstr(fs_name), "FAT32") == 0);

  /* FILETIME -> DOS date/time: 2020-01-02 03:04:06 UTC. */
  uint32_t ft = alloc_guest(8, 4);
  sab_wr32(ft, 0x4B5C9700u);
  sab_wr32(ft + 4, 0x01D5C119u);
  uint32_t dos_date = alloc_guest(2, 2);
  uint32_t dos_time = alloc_guest(2, 2);
  SAB_CHECK(sab_test_call(k32("FileTimeToDosDateTime"), 3, ft, dos_date, dos_time) == 1);
  SAB_CHECK(sab_rd16(dos_date) == 0x5022u);
  SAB_CHECK(sab_rd16(dos_time) == 0x1883u);

  /* Page-file backed mapping. */
  mapping = sab_test_call(k32("CreateFileMappingA"), 6, INVALID_HANDLE_VALUE, 0u,
                          PAGE_READWRITE, 0u, 0x2000u, 0u);
  SAB_CHECK(mapping != 0);
  view = sab_test_call(k32("MapViewOfFile"), 5, mapping, FILE_MAP_WRITE, 0u, 0u,
                       0x1000u);
  SAB_CHECK(view != 0);
  sab_wr32(view, 0xCAFEBABEu);
  SAB_CHECK(sab_rd32(view) == 0xCAFEBABEu);
  SAB_CHECK(sab_test_call(k32("UnmapViewOfFile"), 1, view) == 1);
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, mapping) == 1);

  /* Closing bogus handles. */
  SAB_CHECK(sab_test_call(k32("CloseHandle"), 1, 0xDEAD0000u) == 0);
  SAB_CHECK(sab_test_call(k32("GetLastError"), 0) == 6u);

  char path[PATH_MAX];
  join_path(path, sizeof(path), "Pak/relative.txt");
  remove(path);
  join_path(path, sizeof(path), "Data.pak");
  remove(path);
  join_path(path, sizeof(path), "Pak");
  rmdir(path);
  rmdir(g_dir);
}

int main(void) {
  test_init();
  test_files();
  return 0;
}
