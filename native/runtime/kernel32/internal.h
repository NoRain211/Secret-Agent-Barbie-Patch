/* Internal declarations for the KERNEL32/ADVAPI32/WINMM/OLE32 module.
 *
 * Only files in runtime/kernel32 include this. The public entry points are
 * sab_register_kernel32 (guest.h) and the game-directory setter in
 * sab_kernel32.h.
 */
#ifndef SAB_KERNEL32_INTERNAL_H
#define SAB_KERNEL32_INTERNAL_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sab/guest.h"

/* ── Win32 constants ───────────────────────────────────────────────────── */
#define K32_MAX_PATH 260
#define K32_INVALID_HANDLE_VALUE ((uint32_t)0xFFFFFFFFu)
#define K32_INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define K32_INVALID_SET_FILE_POINTER 0xFFFFFFFFu
#define K32_INVALID_FILE_SIZE 0xFFFFFFFFu

#define ERROR_SUCCESS 0u
#define ERROR_INVALID_FUNCTION 1u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_PATH_NOT_FOUND 3u
#define ERROR_TOO_MANY_OPEN_FILES 4u
#define ERROR_ACCESS_DENIED 5u
#define ERROR_INVALID_HANDLE 6u
#define ERROR_NOT_ENOUGH_MEMORY 8u
#define ERROR_INVALID_BLOCK 9u
#define ERROR_BAD_ENVIRONMENT 10u
#define ERROR_INVALID_ACCESS 12u
#define ERROR_INVALID_DATA 13u
#define ERROR_OUTOFMEMORY 14u
#define ERROR_INVALID_DRIVE 15u
#define ERROR_NO_MORE_FILES 18u
#define ERROR_NOT_READY 21u
#define ERROR_WRITE_FAULT 29u
#define ERROR_READ_FAULT 30u
#define ERROR_GEN_FAILURE 31u
#define ERROR_SHARING_VIOLATION 32u
#define ERROR_HANDLE_EOF 38u
#define ERROR_NOT_SUPPORTED 50u
#define ERROR_FILE_EXISTS 80u
#define ERROR_INVALID_PARAMETER 87u
#define ERROR_DISK_FULL 112u
#define ERROR_NO_UNICODE_TRANSLATION 1113u
#define ERROR_CALL_NOT_IMPLEMENTED 120u
#define ERROR_INSUFFICIENT_BUFFER 122u
#define ERROR_INVALID_NAME 123u
#define ERROR_MOD_NOT_FOUND 126u
#define ERROR_PROC_NOT_FOUND 127u
#define ERROR_NEGATIVE_SEEK 131u
#define ERROR_ALREADY_EXISTS 183u
#define ERROR_ENVVAR_NOT_FOUND 203u
#define ERROR_FILENAME_EXCED_RANGE 206u
#define ERROR_MORE_DATA 234u
#define ERROR_NO_MORE_ITEMS 259u
#define ERROR_DIRECTORY 267u
#define ERROR_INVALID_ADDRESS 487u
#define ERROR_MR_MID_NOT_FOUND 317u

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define GENERIC_ALL 0x10000000u
#define FILE_APPEND_DATA 0x00000004u
#define FILE_WRITE_DATA 0x00000002u

#define FILE_SHARE_READ 0x00000001u
#define FILE_SHARE_WRITE 0x00000002u
#define FILE_SHARE_DELETE 0x00000004u

#define CREATE_NEW 1u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define TRUNCATE_EXISTING 5u

#define FILE_ATTRIBUTE_READONLY 0x00000001u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define FILE_ATTRIBUTE_ARCHIVE 0x00000020u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define FILE_ATTRIBUTE_TEMPORARY 0x00000100u
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u

#define FILE_TYPE_UNKNOWN 0u
#define FILE_TYPE_DISK 1u
#define FILE_TYPE_CHAR 2u
#define FILE_TYPE_PIPE 3u

#define STD_INPUT_HANDLE ((uint32_t)-10)
#define STD_OUTPUT_HANDLE ((uint32_t)-11)
#define STD_ERROR_HANDLE ((uint32_t)-12)

#define DRIVE_UNKNOWN 0u
#define DRIVE_NO_ROOT_DIR 1u
#define DRIVE_REMOVABLE 2u
#define DRIVE_FIXED 3u
#define DRIVE_REMOTE 4u
#define DRIVE_CDROM 5u
#define DRIVE_RAMDISK 6u

#define FILE_CASE_SENSITIVE_SEARCH 0x00000001u
#define FILE_CASE_PRESERVED_NAMES 0x00000002u

#define HEAP_NO_SERIALIZE 0x00000001u
#define HEAP_GENERATE_EXCEPTIONS 0x00000004u
#define HEAP_ZERO_MEMORY 0x00000008u
#define HEAP_REALLOC_IN_PLACE_ONLY 0x00000010u

#define MEM_COMMIT 0x00001000u
#define MEM_RESERVE 0x00002000u
#define MEM_DECOMMIT 0x00004000u
#define MEM_RELEASE 0x00008000u
#define MEM_FREE 0x00010000u

#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define PAGE_WRITECOPY 0x08u
#define PAGE_EXECUTE_READ 0x20u
#define PAGE_EXECUTE_READWRITE 0x40u

#define FILE_MAP_COPY 0x0001u
#define FILE_MAP_WRITE 0x0002u
#define FILE_MAP_READ 0x0004u
#define FILE_MAP_ALL_ACCESS 0x000F001Fu

#define CP_ACP 0u
#define CP_OEMCP 1u
#define CP_THREAD_ACP 3u
#define CP_UTF8 65001u

#define MB_ERR_INVALID_CHARS 0x00000008u
#define WC_NO_BEST_FIT_CHARS 0x00000400u

#define LCMAP_LOWERCASE 0x00000100u
#define LCMAP_UPPERCASE 0x00000200u
#define LCMAP_SORTKEY 0x00000400u
#define LCMAP_BYTEREV 0x00000800u

#define CSTR_LESS_THAN 1u
#define CSTR_EQUAL 2u
#define CSTR_GREATER_THAN 3u

#define NORM_IGNORECASE 0x00000001u
#define NORM_IGNORENONSPACE 0x00000002u
#define NORM_IGNORESYMBOLS 0x00000004u
#define SORT_STRINGSORT 0x00001000u

#define CT_CTYPE1 0x00000001u
#define CT_CTYPE2 0x00000002u
#define CT_CTYPE3 0x00000004u

#define C1_UPPER 0x0001u
#define C1_LOWER 0x0002u
#define C1_DIGIT 0x0004u
#define C1_SPACE 0x0008u
#define C1_PUNCT 0x0010u
#define C1_CNTRL 0x0020u
#define C1_BLANK 0x0040u
#define C1_XDIGIT 0x0080u
#define C1_ALPHA 0x0100u

#define C2_LEFTTORIGHT 0x0001u
#define C2_RIGHTTOLEFT 0x0002u
#define C2_WHITESPACE 0x0003u

#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x00000100u
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x00000200u
#define FORMAT_MESSAGE_FROM_STRING 0x00000400u
#define FORMAT_MESSAGE_FROM_HMODULE 0x00000800u
#define FORMAT_MESSAGE_FROM_SYSTEM 0x00001000u
#define FORMAT_MESSAGE_ARGUMENT_ARRAY 0x00002000u

#define STARTF_USESHOWWINDOW 0x00000001u
#define SW_SHOWNORMAL 1

#define TIME_ZONE_ID_UNKNOWN 0u
#define TIME_ZONE_ID_STANDARD 1u
#define TIME_ZONE_ID_DAYLIGHT 2u

#define EXCEPTION_CONTINUE_SEARCH 0u
#define EXCEPTION_EXECUTE_HANDLER 1u
#define EXCEPTION_CONTINUE_EXECUTION ((uint32_t)-1)

#define EXCEPTION_NONCONTINUABLE 0x00000001u
#define EXCEPTION_UNWINDING 0x00000002u
#define STATUS_UNWIND 0xC0000027u

#define VER_PLATFORM_WIN32_NT 2u

/* ── Shared Win32 structures ───────────────────────────────────────────── */
struct k32_filetime {
  uint32_t low;
  uint32_t high;
};

struct k32_systemtime {
  uint16_t year, month, day_of_week, day;
  uint16_t hour, minute, second, milliseconds;
};

struct k32_find_data {
  uint32_t attributes;
  struct k32_filetime creation_time;
  struct k32_filetime access_time;
  struct k32_filetime write_time;
  uint32_t size_high;
  uint32_t size_low;
  uint32_t reserved0;
  uint32_t reserved1;
  char name[K32_MAX_PATH];
  char alternate_name[14];
};

struct k32_by_handle_info {
  uint32_t attributes;
  struct k32_filetime creation_time;
  struct k32_filetime access_time;
  struct k32_filetime write_time;
  uint32_t volume_serial;
  uint32_t size_high;
  uint32_t size_low;
  uint32_t links;
  uint32_t index_high;
  uint32_t index_low;
};

struct k32_time_zone_information {
  int32_t bias;
  uint16_t standard_name[32];
  struct k32_systemtime standard_date;
  int32_t standard_bias;
  uint16_t daylight_name[32];
  struct k32_systemtime daylight_date;
  int32_t daylight_bias;
};

struct k32_startup_info {
  uint32_t cb;
  uint32_t reserved;
  uint32_t desktop;
  uint32_t title;
  uint32_t x, y, x_size, y_size, x_chars, y_chars, fill_attribute;
  uint32_t flags;
  uint16_t show_window;
  uint16_t reserved2;
  uint32_t reserved2_ptr;
  uint32_t std_input, std_output, std_error;
};

/* ── Shared module state ───────────────────────────────────────────────── */
extern uint32_t g_k32_last_error;
void k32_set_last_error(uint32_t error);

uint64_t k32_now_ns(void);

/* ── Handles (file.c) ──────────────────────────────────────────────────── */
enum k32_handle_type {
  K32_HANDLE_FREE = 0,
  K32_HANDLE_FILE,
  K32_HANDLE_CONSOLE,
  K32_HANDLE_FIND,
  K32_HANDLE_MAPPING,
};

struct k32_handle {
  enum k32_handle_type type;
  int fd;
  bool readable;
  bool writable;
  int64_t pos;
  uint32_t aux; /* console index or mapping index */
  char host_path[4096];
};

struct k32_handle* k32_handle_lookup(uint32_t handle);
uint32_t k32_handle_new(enum k32_handle_type type);
void k32_handle_close(uint32_t handle);
uint32_t k32_std_handle_get(int which); /* 0 stdin, 1 stdout, 2 stderr */
bool k32_std_handle_set(int which, uint32_t handle);

/* ── Paths (path.c) ────────────────────────────────────────────────────── */
/* Maps a guest Win32 path to the host game directory. On success returns 0
 * and writes the host path plus the normalised path relative to the game
 * root (backslash separated, empty for the root). On failure returns a
 * Win32 error code. `allow_missing_leaf` permits the last component to not
 * exist yet (file/directory creation). */
uint32_t k32_path_map(const char* guest_path, bool allow_missing_leaf,
                      char* host_out, size_t host_cap,
                      char* rel_out, size_t rel_cap);
void k32_path_init(void);
const char* k32_game_dir(void);
const char* k32_guest_cwd(void);
void k32_set_guest_cwd_relative(const char* rel);

/* Case-insensitive ASCII helpers shared inside the module. */
int k32_stricmp(const char* a, const char* b);
int k32_strnicmp(const char* a, const char* b, size_t n);
bool k32_wildcard_match(const char* pattern, const char* name);

/* ── Environment and startup (env.c) ───────────────────────────────────── */
void k32_env_reset_cache(void);
const char* k32_env_get(const char* name); /* case-insensitive, NULL if absent */

/* ── Heap, virtual memory, IsBad* (heap.c) ─────────────────────────────── */
bool k32_vm_committed(uint32_t va, uint32_t size);

/* True when [va, va+size) lies inside a mapped file view (file.c). */
bool k32_view_covers(uint32_t va, uint32_t size);

/* ── Code page helpers (strings.c) ─────────────────────────────────────── */
uint32_t k32_cp1252_to_unicode(uint8_t ch);
bool k32_unicode_to_cp1252(uint32_t ch, uint8_t* out);
uint32_t k32_cp437_to_unicode(uint8_t ch);
bool k32_unicode_to_cp437(uint32_t ch, uint8_t* out);
bool k32_effective_codepage(uint32_t codepage, uint32_t* out);

/* ── Guest helpers ─────────────────────────────────────────────────────── */
/* Copies a host C string into a guest buffer, truncating to `cap` (including
 * the terminator). Returns the length copied, excluding the terminator. */
static inline uint32_t k32_copy_to_guest(uint32_t va, const char* s, uint32_t cap) {
  if (va == 0 || cap == 0) return 0;
  size_t len = strlen(s);
  if (len > cap - 1) len = cap - 1;
  memcpy(SAB_G2H(va), s, len);
  sab_wr8(va + (uint32_t)len, 0);
  return (uint32_t)len;
}

/* ── Bridges implemented in each translation unit ──────────────────────── */
/* kernel32.c */
void k32_GetLastError(void);
void k32_SetLastError(void);
void k32_GetVersion(void);
void k32_GetVersionExA(void);
void k32_GetModuleFileNameA(void);
void k32_GetSystemInfo(void);
void k32_GlobalMemoryStatus(void);
void k32_QueryPerformanceFrequency(void);
void k32_QueryPerformanceCounter(void);
void k32_GetSystemTime(void);
void k32_GetLocalTime(void);
void k32_GetTimeZoneInformation(void);
void k32_Sleep(void);
void k32_GetCurrentProcess(void);
void k32_GetCurrentThreadId(void);
void k32_ExitProcess(void);
void k32_TerminateProcess(void);
void k32_InitializeCriticalSection(void);
void k32_EnterCriticalSection(void);
void k32_LeaveCriticalSection(void);
void k32_DeleteCriticalSection(void);
void k32_TlsAlloc(void);
void k32_TlsGetValue(void);
void k32_TlsSetValue(void);
void k32_InterlockedIncrement(void);
void k32_InterlockedDecrement(void);
void k32_InterlockedExchange(void);
void k32_SetUnhandledExceptionFilter(void);
void k32_UnhandledExceptionFilter(void);
void k32_RaiseException(void);
void k32_RtlUnwind(void);
void k32_OutputDebugStringA(void);
void k32_FormatMessageA(void);
void k32_LoadLibraryA(void);
void k32_FreeLibrary(void);
void k32_GetModuleHandleA(void);
void k32_GetProcAddress(void);

/* env.c */
void k32_GetCommandLineA(void);
void k32_GetStartupInfoA(void);
void k32_GetEnvironmentStrings(void);
void k32_GetEnvironmentStringsW(void);
void k32_FreeEnvironmentStringsA(void);
void k32_FreeEnvironmentStringsW(void);
void k32_GetEnvironmentVariableA(void);
void k32_SetEnvironmentVariableA(void);

/* heap.c */
void k32_HeapCreate(void);
void k32_HeapDestroy(void);
void k32_HeapAlloc(void);
void k32_HeapReAlloc(void);
void k32_HeapFree(void);
void k32_HeapSize(void);
void k32_VirtualAlloc(void);
void k32_VirtualFree(void);
void k32_IsBadReadPtr(void);
void k32_IsBadWritePtr(void);
void k32_IsBadCodePtr(void);

/* file.c */
void k32_GetStdHandle(void);
void k32_SetStdHandle(void);
void k32_GetFileType(void);
void k32_SetHandleCount(void);
void k32_CloseHandle(void);
void k32_CreateFileA(void);
void k32_ReadFile(void);
void k32_WriteFile(void);
void k32_SetFilePointer(void);
void k32_GetFileSize(void);
void k32_GetFileInformationByHandle(void);
void k32_FileTimeToDosDateTime(void);
void k32_FlushFileBuffers(void);
void k32_SetEndOfFile(void);
void k32_GetFileAttributesA(void);
void k32_CreateDirectoryA(void);
void k32_GetCurrentDirectoryA(void);
void k32_SetCurrentDirectoryA(void);
void k32_FindFirstFileA(void);
void k32_FindClose(void);
void k32_CreateFileMappingA(void);
void k32_MapViewOfFile(void);
void k32_UnmapViewOfFile(void);
void k32_GetLogicalDrives(void);
void k32_GetDriveTypeA(void);
void k32_GetVolumeInformationA(void);

/* strings.c */
void k32_MultiByteToWideChar(void);
void k32_WideCharToMultiByte(void);
void k32_GetACP(void);
void k32_GetOEMCP(void);
void k32_GetCPInfo(void);
void k32_LCMapStringA(void);
void k32_LCMapStringW(void);
void k32_CompareStringA(void);
void k32_CompareStringW(void);
void k32_GetStringTypeA(void);
void k32_GetStringTypeW(void);

/* registry.c */
void k32_RegOpenKeyExA(void);
void k32_RegQueryValueExA(void);
void k32_RegCloseKey(void);

/* ole32.c */
void k32_timeGetTime(void);
void k32_CoInitialize(void);
void k32_CoUninitialize(void);
void k32_CoCreateInstance(void);

#endif
