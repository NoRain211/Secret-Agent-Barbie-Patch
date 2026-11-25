/* TEB/PEB, stack and startup process parameters. */
#include "internal.h"

#include <stdio.h>
#include <string.h>

#define TEB_PEB_SIZE 0x2000u
#define PEB_LDR_VA 0x00011800u
#define PEB_LDR_SIZE 0x28u

static char g_command_line[4096];

static uint32_t guest_wide_from_utf8(const char* s) {
  if (s == NULL) return 0;
  size_t len = strlen(s);
  if (len > (UINT32_MAX / 2) - 2) return 0;
  uint32_t bytes = (uint32_t)((len + 1) * 2);
  uint32_t va = sab_guest_alloc(bytes, 2);
  if (va == 0) return 0;
  for (size_t i = 0; i <= len; ++i) {
    sab_wr16(va + (uint32_t)(i * 2), (uint8_t)s[i]); /* CP1252 bytes for ASCII */
  }
  return va;
}

static void write_unicode_string(uint32_t va, uint32_t string_va, uint32_t bytes) {
  sab_wr16(va + 0, (uint16_t)(bytes >= 2 ? bytes - 2 : 0)); /* Length */
  sab_wr16(va + 2, (uint16_t)bytes);                        /* MaximumLength */
  sab_wr32(va + 4, string_va);
}

bool sab_core_process_init(const char* command_line) {
  if (g_mem == NULL) return false;
  if (!sab_core_mem_commit(SAB_TEB_VA, TEB_PEB_SIZE, SAB_PAGE_READWRITE)) {
    return false;
  }
  if (!sab_core_mem_commit(SAB_STACK_BASE, SAB_STACK_TOP - SAB_STACK_BASE,
                           SAB_PAGE_READWRITE)) {
    return false;
  }
  memset(g_mem + SAB_TEB_VA, 0, TEB_PEB_SIZE);
  memset(g_mem + SAB_STACK_BASE, 0, SAB_STACK_TOP - SAB_STACK_BASE);

  const char* exe = sab_core_exe_path();
  if (command_line != NULL && command_line[0] != '\0') {
    snprintf(g_command_line, sizeof(g_command_line), "%s", command_line);
  } else if (exe != NULL && exe[0] != '\0') {
    snprintf(g_command_line, sizeof(g_command_line), "\"%s\"", exe);
  } else {
    snprintf(g_command_line, sizeof(g_command_line), "SecretAgent.exe");
  }

  /* TEB */
  sab_wr32(SAB_TEB_VA + 0x00, 0xFFFFFFFFu); /* end of SEH chain */
  sab_wr32(SAB_TEB_VA + 0x04, SAB_STACK_TOP);  /* stack base (high) */
  sab_wr32(SAB_TEB_VA + 0x08, SAB_STACK_BASE); /* stack limit (low) */
  sab_wr32(SAB_TEB_VA + 0x18, SAB_TEB_VA);     /* self */
  sab_wr32(SAB_TEB_VA + 0x20, 1);              /* process id */
  sab_wr32(SAB_TEB_VA + 0x24, 1);              /* thread id */
  sab_wr32(SAB_TEB_VA + 0x2C, SAB_TLS_ARRAY_VA);
  sab_wr32(SAB_TEB_VA + 0x30, SAB_PEB_VA);

  /* PEB */
  uint32_t image_base = sab_core_image_base();
  sab_wr32(SAB_PEB_VA + 0x08, image_base);
  sab_wr32(SAB_PEB_VA + 0x0C, PEB_LDR_VA);
  sab_wr32(SAB_PEB_VA + 0x10, SAB_PROCESS_PARAMS_VA);
  sab_wr32(SAB_PEB_VA + 0x18, 0); /* ProcessHeap (the game uses imported Heap*) */

  /* Empty PEB_LDR_DATA: all three list heads point at themselves. */
  memset(g_mem + PEB_LDR_VA, 0, PEB_LDR_SIZE);
  sab_wr32(PEB_LDR_VA + 0x00, PEB_LDR_SIZE); /* Length */
  sab_wr32(PEB_LDR_VA + 0x04, 1);            /* Initialized */
  sab_wr32(PEB_LDR_VA + 0x0C, PEB_LDR_VA + 0x0C);
  sab_wr32(PEB_LDR_VA + 0x10, PEB_LDR_VA + 0x0C);
  sab_wr32(PEB_LDR_VA + 0x14, PEB_LDR_VA + 0x14);
  sab_wr32(PEB_LDR_VA + 0x18, PEB_LDR_VA + 0x14);
  sab_wr32(PEB_LDR_VA + 0x1C, PEB_LDR_VA + 0x1C);
  sab_wr32(PEB_LDR_VA + 0x20, PEB_LDR_VA + 0x1C);

  /* RTL_USER_PROCESS_PARAMETERS */
  uint32_t params = SAB_PROCESS_PARAMS_VA;
  sab_wr32(params + 0x00, 0x400); /* MaximumLength */
  sab_wr32(params + 0x04, 0x400); /* Length */

  const char* dir = sab_core_game_dir();
  if (dir == NULL || dir[0] == '\0') dir = ".";
  uint32_t wide_dir = guest_wide_from_utf8(dir);
  uint32_t wide_exe = guest_wide_from_utf8(exe ? exe : "SecretAgent.exe");
  uint32_t wide_cmd = guest_wide_from_utf8(g_command_line);
  if (wide_dir == 0 || wide_exe == 0 || wide_cmd == 0) return false;
  uint32_t dir_bytes = (uint32_t)((strlen(dir) + 1) * 2);
  uint32_t exe_bytes =
      (uint32_t)((strlen(exe ? exe : "SecretAgent.exe") + 1) * 2);
  uint32_t cmd_bytes = (uint32_t)((strlen(g_command_line) + 1) * 2);

  /* CURDIR at +0x24 */
  sab_wr16(params + 0x24, (uint16_t)(dir_bytes >= 2 ? dir_bytes - 2 : 0));
  sab_wr16(params + 0x26, (uint16_t)dir_bytes);
  sab_wr32(params + 0x28, wide_dir);
  write_unicode_string(params + 0x38, wide_exe, exe_bytes);
  write_unicode_string(params + 0x40, wide_cmd, cmd_bytes);

  /* Environment: an empty double-null UTF-16 block. */
  uint32_t env = sab_guest_alloc(4, 2);
  if (env == 0) return false;
  sab_wr16(env + 0, 0);
  sab_wr16(env + 2, 0);
  sab_wr32(params + 0x48, env);

  /* Registers.  ebp is a local in generated functions; g_seh_ebp starts at 0. */
  g_eax = g_ecx = g_edx = g_ebx = g_esi = g_edi = 0;
  g_esp = SAB_STACK_INITIAL_ESP;
  g_seh_ebp = 0;
  g_fs_base = SAB_TEB_VA;
  g_unhandled_exception_filter = 0;
  return true;
}

uint32_t sab_core_teb_va(void) { return SAB_TEB_VA; }
uint32_t sab_core_peb_va(void) { return SAB_PEB_VA; }
uint32_t sab_core_process_parameters_va(void) { return SAB_PROCESS_PARAMS_VA; }

const char* sab_core_command_line_a(void) { return g_command_line; }
