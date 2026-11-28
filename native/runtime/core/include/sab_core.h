/* Runtime-core services shared with the other runtime modules.
 *
 * This header is owned by runtime/core.  It is not part of the public
 * sab/guest.h contract; the declarations here are the helpers kernel32 (and
 * the recompiled code, for the SEH hooks) need from the core.  See
 * CONTRACT_REQUESTS.md for the proposed contract changes.
 */
#ifndef SAB_CORE_H
#define SAB_CORE_H

#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sab/guest.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Memory map (DESIGN.md) ─────────────────────────────────────────────── */
#define SAB_NULL_GUARD_END 0x00010000u
#define SAB_TEB_VA          0x00010000u
#define SAB_PEB_VA          0x00011000u
#define SAB_PROCESS_PARAMS_VA 0x00011400u
#define SAB_TLS_ARRAY_VA    0x00010E00u
#define SAB_TLS_SLOTS       64u
#define SAB_SEH_SCRATCH_VA  0x00010800u
#define SAB_STACK_BASE      0x01000000u
#define SAB_STACK_TOP       0x01800000u
#define SAB_STACK_INITIAL_ESP 0x017FFFF0u
#define SAB_HEAP_BASE       0x02000000u
#define SAB_HEAP_LIMIT      0x38000000u /* heap grows up to here */
#define SAB_PAGE_ARENA_BASE 0x38000000u /* VirtualAlloc arena grows down */
#define SAB_PAGE_ARENA_END  0x40000000u
#define SAB_HOST_FN_BASE    0xFE000000u
#define SAB_HOST_FN_STRIDE  16u
#define SAB_HOST_FN_LIMIT   0xFF000000u

/* Win32 PAGE_* values, reused by the page helpers so kernel32 can pass the
 * PAGE_* constants it receives straight through. */
#define SAB_PAGE_NOACCESS          0x00000001u
#define SAB_PAGE_READONLY          0x00000002u
#define SAB_PAGE_READWRITE         0x00000004u
#define SAB_PAGE_WRITECOPY         0x00000008u
#define SAB_PAGE_EXECUTE           0x00000010u
#define SAB_PAGE_EXECUTE_READ      0x00000020u
#define SAB_PAGE_EXECUTE_READWRITE 0x00000040u
#define SAB_PAGE_EXECUTE_WRITECOPY 0x00000080u
#define SAB_PAGE_GUARD             0x00000100u
#define SAB_PAGE_NOCACHE           0x00000200u

/* ── Guest memory ───────────────────────────────────────────────────────── */
/* Reserves the 4 GiB guest window (PROT_NONE).  Idempotent. */
bool sab_core_mem_init(void);
/* Low-level page-granular operations.  `va`/`size` are rounded to pages.
 * These do not track allocations; use the sab_core_pages_* family below for
 * VirtualAlloc.  Return false on a bad range or mprotect failure. */
bool sab_core_mem_commit(uint32_t va, uint32_t size, uint32_t page_prot);
bool sab_core_mem_decommit(uint32_t va, uint32_t size);
bool sab_core_mem_protect(uint32_t va, uint32_t size, uint32_t page_prot);
/* True when every page of [va, va+size) has at least the requested PAGE_*
 * access (read/write/execute).  Backs IsBadReadPtr/IsBadWritePtr/IsBadCodePtr
 * and VirtualQuery. */
bool sab_core_mem_accessible(uint32_t va, uint32_t size, uint32_t page_prot);

/* ── Page allocations (VirtualAlloc backing) ────────────────────────────────
 * A reservation/commit tracker over the guest address space.  A page range is
 * reserved with prot 0 and becomes committed when committed.  The arena used
 * by hint-less allocations grows down from SAB_PAGE_ARENA_END, away from the
 * heap which grows up from SAB_HEAP_BASE.
 */
uint32_t sab_core_pages_alloc(uint32_t hint_va, uint32_t size, uint32_t page_prot);
uint32_t sab_core_pages_reserve(uint32_t hint_va, uint32_t size);
bool sab_core_pages_commit(uint32_t va, uint32_t size, uint32_t page_prot);
bool sab_core_pages_decommit(uint32_t va, uint32_t size);
bool sab_core_pages_free(uint32_t va, uint32_t size);

/* ── Guest heap ─────────────────────────────────────────────────────────── */
/* Reallocates preserving the old contents; returns 0 on failure.  Size 0 is
 * treated as a minimum-size allocation, like HeapReAlloc. */
uint32_t sab_core_heap_realloc(uint32_t va, uint32_t size);
/* Usable capacity of an allocation, 0 if `va` is not a live heap block. */
uint32_t sab_core_heap_size(uint32_t va);
/* True if [va, va+size) lies inside the committed part of the heap. */
bool sab_core_heap_owns(uint32_t va, uint32_t size);
/* Diagnostics.  Any output pointer may be NULL. */
void sab_core_heap_stats(uint32_t* committed_bytes, uint32_t* free_bytes,
                         uint32_t* live_blocks);

/* ── PE image ───────────────────────────────────────────────────────────── */
struct sab_core_section {
  char name[9];
  uint32_t va;
  uint32_t vsize;
  uint32_t raw_size;
  uint32_t characteristics;
};

struct sab_core_import {
  const char* dll;
  const char* name; /* NULL for ordinal imports */
  uint16_t ordinal;
  uint32_t slot_va;  /* IAT slot VA */
  uint32_t bound_va; /* synthetic host-function VA written into the slot */
  bool bound;        /* false when bound_va is an unimplemented stub */
};

/* Loads a PE32 image at its fixed image base 0x400000.  On failure fills
 * `error` and leaves the previous image bookkeeping untouched. */
bool sab_core_load_image(const uint8_t* data, size_t size, const char* source_name,
                         char* error, size_t error_size);
bool sab_core_load_image_file(const char* path, char* error, size_t error_size);
/* Loads <game_dir>/SecretAgent.exe and remembers the game/dir paths. */
bool sab_core_load_game(const char* game_dir, char* error, size_t error_size);
/* Writes sab_lookup_export() results into every IAT slot and logs a summary.
 * Module registration must have run before this. */
bool sab_core_bind_imports(void);

const char* sab_core_game_dir(void);
const char* sab_core_exe_path(void);
const char* sab_core_image_source(void);
uint32_t sab_core_image_base(void);
uint32_t sab_core_image_size(void);
uint32_t sab_core_entry_va(void);
uint32_t sab_core_text_base(void);
uint32_t sab_core_text_size(void);
bool sab_core_va_is_code(uint32_t va);
size_t sab_core_section_count(void);
const struct sab_core_section* sab_core_section_at(size_t index);
size_t sab_core_import_count(void);
const struct sab_core_import* sab_core_import_at(size_t index);

/* ── Process environment (TEB/PEB/stack) ────────────────────────────────── */
/* Commits the stack and TEB/PEB pages, fills the TEB/PEB, and resets the
 * register globals.  `command_line` may be NULL to use the exe path. */
bool sab_core_process_init(const char* command_line);
uint32_t sab_core_teb_va(void);
uint32_t sab_core_peb_va(void);
uint32_t sab_core_process_parameters_va(void);
const char* sab_core_command_line_a(void);

/* ── Registry / dispatch helpers ────────────────────────────────────────── */
sab_fn sab_core_lookup_recomp(uint32_t va);
/* Nearest recompiled function at or below `va` (for diagnostics). */
uint32_t sab_core_nearest_recomp(uint32_t va);
/* Checks that the generated table is sorted and has no null bodies. */
bool sab_core_validate_func_table(void);
uint32_t sab_core_host_fn_count(void);
/* Debug name of a synthetic host-function VA, or NULL. */
const char* sab_core_host_fn_name(uint32_t va);
/* Name of the host function currently executing (for generic bridges). */
const char* sab_core_current_host_fn_name(void);
void sab_core_trace_icall(bool enable);

/* Tail-call dispatch for a guest `jmp r/m32`: no return address is popped for
 * recompiled targets; host thunks are dispatched like a normal call (which
 * performs the callee's ret N cleanup).  Also consumes a pending SEH resume
 * when the target is the continuation address. */
void sab_ijump(uint32_t va);

/* ── SEH host-frame cooperation for the recompiler ──────────────────────── */
/* Recompiled functions that install an SEH frame must call SAB_SEH_TRY in
 * their own C frame before pushing the prolog, then bind the guest frame VA
 * after the prolog installed it, and leave at the normal epilog:
 *
 *   struct sab_seh_host_frame _seh;
 *   if (SAB_SEH_TRY(_seh, 0x00401234u)) {
 *     g_esp = sab_seh_resume_esp();
 *     ebp = sab_seh_resume_ebp();
 *     switch (sab_seh_resume_eip()) {
 *     case 0x00401300u: goto loc_401300;   // __except/catch continuations
 *     ...
 *     default: sab_fatal("SEH resume to unknown EIP 0x%08x", ...);
 *     }
 *   }
 *   ... prolog ...
 *   sab_seh_host_bind(&_seh);
 *   ... body ...
 *   sab_seh_host_leave(&_seh);
 *
 * A guest `jmp [registration+0x18]` continuation is replaced by
 * sab_seh_resume_frame(registration).
 */
struct sab_seh_host_frame {
  jmp_buf jb;
  uint32_t func_va;  /* VA of the guest function owning this host frame */
  uint32_t frame_va; /* guest EXCEPTION_REGISTRATION VA, 0 until bound */
  uint32_t entry_esp;
  uint32_t bound_esp;
  struct sab_seh_host_frame* prev;
};

#define SAB_SEH_TRY(hf, func_va) \
  (sab_seh_host_push(&(hf), (uint32_t)(func_va)), setjmp((hf).jb))

void sab_seh_host_push(struct sab_seh_host_frame* hf, uint32_t func_va);
void sab_seh_host_bind(struct sab_seh_host_frame* hf);
void sab_seh_host_leave(struct sab_seh_host_frame* hf);

uint32_t sab_seh_resume_eip(void);
uint32_t sab_seh_resume_esp(void);
uint32_t sab_seh_resume_ebp(void);
/* Restores eip/esp/ebp from the guest registration and resumes the C frame
 * that owns them.  Never returns. */
_Noreturn void sab_seh_resume_frame(uint32_t registration_va);
/* Resumes the C frame that owns the guest registration (a C++ catch
 * continuation, jumped to by the CRT's _JumpToContinuation).  Never returns. */
_Noreturn void sab_seh_resume_to(uint32_t registration_va, uint32_t eip, uint32_t esp,
                                 uint32_t ebp);
/* Resumes a pending continuation installed by sab_seh_unwind(). */
_Noreturn void sab_seh_resume_pending(void);
bool sab_seh_resume_is_pending(void);

/* ── Logging ────────────────────────────────────────────────────────────── */
/* Opens <directory>/sab_native.log for writing.  Logging still works (to
 * stderr) if the file cannot be opened. */
bool sab_core_log_init(const char* directory);
const char* sab_core_log_path(void);

#ifdef __cplusplus
}
#endif
#endif /* SAB_CORE_H */
