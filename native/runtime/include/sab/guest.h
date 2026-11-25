/* Guest machine model shared by the recompiled game code and the runtime.
 *
 * The game is a 32-bit x86 Windows program (image base 0x00400000). It is
 * statically recompiled to C (native/recomp) and runs inside a 64-bit Linux
 * process. Guest memory is one 4 GiB reservation; a guest virtual address
 * (VA) is a uint32_t offset into it. Registers are globals, following the
 * xboxrecomp register model (ebp is a local in generated functions).
 *
 * This header is the contract between modules. Change it only through the
 * integrator (see native/DESIGN.md).
 */
#ifndef SAB_GUEST_H
#define SAB_GUEST_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Registers ─────────────────────────────────────────────────────────── */
extern uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp;
extern uint32_t g_seh_ebp; /* xboxrecomp SEH bridge, see register-model.md */
/* FS segment base (guest VA of the current TEB). fs:[n] == MEM32(g_fs_base + n). */
extern uint32_t g_fs_base;

/* ── Guest memory ──────────────────────────────────────────────────────── */
extern uint8_t* g_mem; /* host address of guest VA 0 */

#define SAB_G2H(va) ((void*)(g_mem + (uint32_t)(va)))
/* NULL-preserving pointer conversion for API arguments. */
#define SAB_PTR(va) ((uint32_t)(va) ? SAB_G2H(va) : NULL)
#define SAB_H2G(p) ((uint32_t)((uint8_t*)(p) - g_mem))

/* Unaligned-safe little-endian accessors (host is little-endian x86_64/arm64). */
static inline uint8_t sab_rd8(uint32_t va) { return g_mem[va]; }
static inline uint16_t sab_rd16(uint32_t va) { uint16_t v; memcpy(&v, g_mem + va, 2); return v; }
static inline uint32_t sab_rd32(uint32_t va) { uint32_t v; memcpy(&v, g_mem + va, 4); return v; }
static inline void sab_wr8(uint32_t va, uint8_t v) { g_mem[va] = v; }
static inline void sab_wr16(uint32_t va, uint16_t v) { memcpy(g_mem + va, &v, 2); }
static inline void sab_wr32(uint32_t va, uint32_t v) { memcpy(g_mem + va, &v, 4); }

/* Lvalue forms used by generated code (x86 tolerates unaligned access). */
#define MEM8(va) (*(uint8_t*)SAB_G2H(va))
#define MEM16(va) (*(uint16_t*)SAB_G2H(va))
#define MEM32(va) (*(uint32_t*)SAB_G2H(va))

static inline void sab_push(uint32_t v) { g_esp -= 4; sab_wr32(g_esp, v); }
static inline uint32_t sab_pop(void) { uint32_t v = sab_rd32(g_esp); g_esp += 4; return v; }

/* Guest heap (runtime/core). Memory is zeroed. Returns 0 on failure. */
uint32_t sab_guest_alloc(uint32_t size, uint32_t align);
void sab_guest_free(uint32_t va);
/* Copy a host C string into fresh guest memory. */
uint32_t sab_guest_strdup(const char* s);

/* ── Calls between guest and host ──────────────────────────────────────── */
typedef void (*sab_fn)(void);

/* Recompiled functions, emitted by native/recomp into gen/func_table.c. */
struct sab_func_entry {
  uint32_t va;
  sab_fn fn;
};
extern const struct sab_func_entry sab_recomp_funcs[];
extern const size_t sab_recomp_func_count;
extern const uint32_t sab_recomp_entry_va; /* PE AddressOfEntryPoint VA */

/* Calls the guest code at `va` (a recompiled function, import thunk or
 * registered host function). Lifted code uses this for every indirect call
 * and for calls through the IAT. Before calling, the caller has pushed the
 * arguments and the return address, exactly as `call` does; the callee pops
 * the return address (and, for stdcall, its arguments) as `ret N` does.
 * Unknown targets abort with a diagnostic naming the VA. */
void sab_icall(uint32_t va);

/* Calls a guest function from host code (window procedures, enumeration
 * callbacks). Pushes args right to left and a sentinel return address,
 * dispatches, then restores g_esp, so stdcall and cdecl callees both work.
 * Callee-saved registers (ebx, esi, edi) are preserved for the host. */
uint32_t sab_call_guest(uint32_t va, int nargs, const uint32_t* args);

/* ── Host functions callable from the guest ("bridges") ────────────────── */
/* A bridge implements one Win32 export or COM method in host C. When it
 * runs, the return address is already popped, so argument n (0-based) is at
 * ARG(n). It returns its value in g_eax (and g_edx for 64-bit results).
 * The dispatcher then pops `arg_bytes` (stdcall cleanup; 0 for cdecl and
 * varargs). COM methods are stdcall with `this` as ARG(0). */
#define ARG(n) sab_rd32(g_esp + 4u * (uint32_t)(n))
#define ARGPTR(n) SAB_PTR(ARG(n))

/* Registers a host function and returns a synthetic guest VA that the guest
 * can call (used for COM vtables and GetProcAddress results). */
uint32_t sab_register_host_fn(const char* debug_name, sab_fn fn, uint32_t arg_bytes);

/* Named exports, looked up for IAT binding and GetProcAddress. */
struct sab_export {
  const char* dll;  /* upper-case base name, e.g. "KERNEL32.DLL" */
  const char* name; /* export name, or NULL when exported by ordinal only */
  uint16_t ordinal; /* 0 when exported by name */
  sab_fn fn;
  uint32_t arg_bytes;
};
void sab_register_exports(const struct sab_export* exports, size_t count);
/* Returns the guest VA of an export (registering it on first use), or 0. */
uint32_t sab_lookup_export(const char* dll, const char* name, uint16_t ordinal);

/* Builds a COM object in guest memory: allocates a vtable of synthetic VAs
 * for `methods` and an object whose first dword points to it, followed by
 * `extra_bytes` of zeroed guest storage. Returns the object's guest VA. */
struct sab_com_method {
  const char* name;
  sab_fn fn;
  uint32_t arg_bytes; /* including `this` */
};
uint32_t sab_com_new(const struct sab_com_method* methods, size_t count, uint32_t extra_bytes);

/* ── Structured exception handling (runtime/core) ─────────────────────── */
/* Dispatches the EXCEPTION_RECORD at `record_va` through the fs:[0] handler
 * chain, calling MSVC frame handlers via sab_call_guest. Used by
 * RaiseException. Returns only if a handler returns ExceptionContinueExecution;
 * an unhandled exception calls the filter set by SetUnhandledExceptionFilter,
 * then terminates. */
void sab_seh_raise(uint32_t record_va);
/* RtlUnwind: calls handlers with the unwinding flag for every frame above
 * `target_frame_va`, then sets fs:[0] to it. */
void sab_seh_unwind(uint32_t target_frame_va, uint32_t record_va);
/* SetUnhandledExceptionFilter state, shared by kernel32 and core. */
extern uint32_t g_unhandled_exception_filter;

/* ── Module registration (each runtime module defines its function) ───── */
void sab_register_kernel32(void); /* KERNEL32, ADVAPI32, WINMM (timeGetTime), OLE32 */
void sab_register_user32(void);   /* USER32, GDI32 */
void sab_register_ddraw(void);    /* DDRAW: DirectDrawCreateEx, DirectDrawEnumerateA */
void sab_register_d3d(void);      /* no exports; Direct3D7 is reached via IDirectDraw7::QueryInterface */
void sab_register_dsound(void);   /* DSOUND ordinal 1 = DirectSoundCreate */
void sab_register_video(void);    /* WINMM mciSendCommandA (AVI playback) */
void sab_register_dinput(void);   /* DINPUT: DirectInputCreateA */

/* ── Diagnostics ───────────────────────────────────────────────────────── */
void sab_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
/* Logs an unimplemented API once per name and continues. */
void sab_unimplemented(const char* what);
_Noreturn void sab_fatal(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

#ifdef __cplusplus
}
#endif
#endif
