# runtime/core contract requests

The core builds and tests standalone with the local shim header
`runtime/core/include/sab_core.h`.  The items below are the changes the
integrator (or the owning module) needs to make for the rest of the port to
use the real core.  Nothing here changes `sab/guest.h` in this branch.

## 1. Make `sab_core.h` visible to every runtime module

Kernel32 needs the heap, page, image and process helpers.  Today the module
libraries are configured before `runtime/core` (top-level `foreach` order), so
they cannot `target_link_libraries(... sab_core)`, and `sab_core` is not on
their include path.

Proposed top-level change (one line, no target ordering problem):

```cmake
target_include_directories(sab_headers INTERFACE
  runtime/include
  runtime/core/include)
```

The final executable already links the module libraries before `sab_core`, so
references from `sab_kernel32`/etc. to the helpers below resolve.  If a module
wants an explicit dependency instead, `runtime/core` must be split into a
library target created before the module loop and the executable created
after it.

The exact kernel32-facing declarations are in `runtime/core/include/sab_core.h`;
the important ones are:

```c
/* Heap (0x02000000-0x37FFFFFF, grows upward) */
uint32_t sab_core_heap_realloc(uint32_t va, uint32_t size);
uint32_t sab_core_heap_size(uint32_t va);       /* HeapSize */
bool     sab_core_heap_owns(uint32_t va, uint32_t size);

/* Page-granular VirtualAlloc backing (arena 0x38000000-0x3FFFFFFF grows down) */
uint32_t sab_core_pages_alloc(uint32_t hint, uint32_t size, uint32_t page_prot);
uint32_t sab_core_pages_reserve(uint32_t hint, uint32_t size);
bool     sab_core_pages_commit(uint32_t va, uint32_t size, uint32_t page_prot);
bool     sab_core_pages_decommit(uint32_t va, uint32_t size);
bool     sab_core_pages_free(uint32_t va, uint32_t size); /* size 0 releases all */

/* Raw page protection (MapViewOfFile, VirtualProtect, etc.) */
bool sab_core_mem_commit(uint32_t va, uint32_t size, uint32_t page_prot);
bool sab_core_mem_decommit(uint32_t va, uint32_t size);
bool sab_core_mem_protect(uint32_t va, uint32_t size, uint32_t page_prot);

/* Current access check, backed by a per-page access bitmap.  Use this for
 * IsBadReadPtr / IsBadWritePtr / IsBadCodePtr / VirtualQuery:
 *   read  -> SAB_PAGE_READONLY
 *   write -> SAB_PAGE_READWRITE
 *   code  -> SAB_PAGE_EXECUTE_READ
 */
bool sab_core_mem_accessible(uint32_t va, uint32_t size, uint32_t page_prot);
```

`IsBadCodePtr` must special-case synthetic host-function VAs (they are
callable but deliberately never mapped): return FALSE when
`sab_core_host_fn_name(va) != NULL`, otherwise use
`sab_core_mem_accessible(va, 1, SAB_PAGE_EXECUTE_READ)`.

`page_prot` takes the Win32 `PAGE_*` values passed through unchanged.
`VirtualAlloc` should prefer `sab_core_pages_alloc(0, ...)`; fixed addresses
inside the whole heap range (`0x02000000-0x37FFFFFF`) are deliberately
rejected so a later heap growth cannot overwrite them.

Image/process helpers:

```c
bool     sab_core_load_game(const char* game_dir, char* err, size_t err_size);
const char* sab_core_game_dir(void);
const char* sab_core_exe_path(void);        /* host path of SecretAgent.exe */
const char* sab_core_image_source(void);
uint32_t sab_core_image_base(void);         /* 0x00400000 */
uint32_t sab_core_image_size(void);
uint32_t sab_core_entry_va(void);
uint32_t sab_core_text_base(void);
uint32_t sab_core_text_size(void);
bool     sab_core_va_is_code(uint32_t va);
size_t   sab_core_import_count(void);
const struct sab_core_import* sab_core_import_at(size_t i);
uint32_t sab_core_teb_va(void);
uint32_t sab_core_peb_va(void);
uint32_t sab_core_process_parameters_va(void);
const char* sab_core_command_line_a(void);
```

`GetCommandLineA`, `GetModuleFileNameA` and the startup `STARTUPINFO` can be
answered from these instead of duplicating the strings.

## 2. Add the indirect-jump primitive to `sab/guest.h`

Recompiled `jmp r/m32` instructions must preserve tail-call semantics (do not
pop a return address for a recompiled target), which `sab_icall` cannot do.
Add to `sab/guest.h` next to `sab_icall`:

```c
/* Guest `jmp r/m32`.  For a recompiled target this is a tail call: no return
 * address is popped here.  A synthetic host-function target is dispatched
 * through the normal bridge cleanup.  Also consumes a pending SEH
 * continuation when `va` is the continuation address. */
void sab_ijump(uint32_t va);
```

It is implemented in `runtime/core/src/call.c` and currently declared in
`sab_core.h` so generated code that includes that header builds today.

## 3. Recompiler cooperation for SEH (required for MSVC6 `_except_handler3`)

The game's MSVC 6 CRT handler is recompiled guest code.  When a filter
matches, the handler stores a continuation EIP/ESP/EBP in its registration
record (`+0x18`, `+0x1c`, `+0x20`), calls `RtlUnwind`, and finishes with
`mov esp,[reg+0x1c]; mov ebp,[reg+0x20]; jmp [reg+0x18]`.  That cannot be
turned into a C call into the middle of another function.  Core therefore
provides one host `setjmp` per guest SEH frame and a resume entry point.

The recompiler must emit, for every guest function that installs an
`fs:[0]` exception registration (the `push -1; push handler; mov eax,fs:[0];
push eax; mov fs:[0],esp` pattern or a `__SEH_prolog` call):

```c
#include "sab_core.h"   /* available through sab_core's PUBLIC include dir */

void sub_00401234(void) {
  uint32_t ebp;
  struct sab_seh_host_frame _seh;

  if (SAB_SEH_TRY(_seh, 0x00401234u)) {
    g_esp = sab_seh_resume_esp();
    ebp = sab_seh_resume_ebp();
    g_seh_ebp = ebp;   /* __SEH_epilog reads the bridge */
    switch (sab_seh_resume_eip()) {
    case 0x00401300u: goto loc_401300;   /* every __except/catch target */
    case 0x00401380u: goto loc_401380;
    default:
      sab_fatal("SEH resume to unknown EIP 0x%08x", sab_seh_resume_eip());
    }
  }

  /* ... normal prolog, including the fs:[0] installation ... */
  sab_seh_host_bind(&_seh);   /* reads the newly installed frame from fs:[0] */

  /* ... body ... */

  sab_seh_host_leave(&_seh);  /* on the normal __SEH_epilog / function exit */
}
```

Notes:

- `SAB_SEH_TRY` must be in the generated function's own C frame (it expands
  to `sab_seh_host_push(...), setjmp(...)`).  Do not wrap it in a helper.
- Pass the guest function's VA as the second argument.  Core uses it to match
  a continuation to the C frame that must be resumed.
- The switch must cover every address the handler can store at
  `registration+0x18`.  The safe option is to emit a case for every basic
  block label in a function that has an SEH frame; the scope-table handler
  addresses are the normal subset.
- Indirect jumps (`jmp r/m32`) should be emitted as `sab_ijump(target)`.
  In particular the CRT handler's final `jmp [reg+0x18]` may be emitted as
  `sab_seh_resume_frame(reg)` if the recompiler recognizes the sequence.
  Core supports both:
  - `sab_seh_resume_frame(reg)` reads the record and resumes directly;
  - `sab_ijump(reg_continuation)` consumes the pending continuation that
    `sab_seh_unwind` records when `RtlUnwind` targets the current top frame
    (the `_local_unwind2` case).
- The generated code should keep `g_seh_ebp = ebp` after the prolog and before
  calls that can throw.  Core has no other way to fill `CONTEXT.Ebp` for a
  fault raised inside a nested call.
- The rest of the SEH API is in `sab_core.h`:
  `sab_seh_resume_eip/esp/ebp`, `sab_seh_host_push/bind/leave`,
  `sab_seh_resume_frame`, `sab_seh_resume_pending`.

If the recompiler cannot emit the setjmp hooks yet, the game still builds and
runs until the first handled exception; `sab_seh_raise`/`sab_seh_unwind`
dispatch handlers correctly, but an executed `__except`/`catch` block cannot
resume the interrupted C frame.

One protocol detail needs integration-time verification: `guest.h` and the
fake core specify that `sab_seh_unwind` leaves `fs:[0]` equal to the target
frame, and that is what the implementation does.  MSVC 6's `_local_unwind2`
(0x4f75b1 in the game) saves the incoming `fs:[0]`, calls `RtlUnwind`, then
splices that saved frame back in.  If real execution shows a broken exception
chain after a handled exception, the likely fix is for `RtlUnwind` to leave
`fs:[0]` at `target_frame->prev` (the target frame is unwound and is
re-installed by that epilog); this is a one-line change in
`sab_seh_unwind`/the kernel32 RtlUnwind bridge and should be verified with the
recompiled handler.

## 4. Generated function table (`func_table.c`)

`runtime/core` binary-searches `sab_recomp_funcs`, so the table must be:

```c
const struct sab_func_entry sab_recomp_funcs[] = {
  {0x00401000u, sub_00401000},
  {0x00401010u, sub_00401010},
  /* ... strictly increasing VA, no duplicates, no NULL fn ... */
};
const size_t sab_recomp_func_count = sizeof(sab_recomp_funcs) / sizeof(sab_recomp_funcs[0]);
const uint32_t sab_recomp_entry_va = 0x004F8470u; /* PE AddressOfEntryPoint */
```

The entry point must be present in the table (the executable dispatches it
through `sab_icall`) and must equal the PE `AddressOfEntryPoint`; `main`
checks both.  `sab_core_validate_func_table()` checks sortedness and non-NULL
bodies at startup and aborts with a diagnostic otherwise.

## 5. Generated CMake fragment

With `-DSAB_GEN_DIR=<dir>`, `runtime/core/CMakeLists.txt` does:

```cmake
include("${SAB_GEN_DIR}/sources.cmake")
target_sources(secret-agent-barbie PRIVATE ${SAB_GEN_SOURCES})
```

As specified in DESIGN.md, `sources.cmake` must set `SAB_GEN_SOURCES` to
**absolute** paths and must include the generated `func_table.c` (or an
equivalent file defining the three symbols above).  The generated sources are
compiled into the executable, not into `sab_core`.

## 6. Game directory and logging

`main()` accepts `--game-dir DIR` and `--trace-icall`, reads `SAB_GAME_DIR`,
and otherwise uses the executable's directory.  It resolves the directory,
changes the process CWD to it, loads `SecretAgent.exe`, and opens
`<game dir>/sab_native.log` (truncated each run, stderr is always mirrored).
Kernel32's `GetCurrentDirectoryA` should return this directory and
`GetModuleFileNameA` should use `sab_core_exe_path()`.

## 7. Minor notes

- `SetUnhandledExceptionFilter` stores a guest VA in
  `g_unhandled_exception_filter`.  Core calls it with an `EXCEPTION_POINTERS`
  (`{ExceptionRecord*, ContextRecord*}`) before exiting with the exception
  code in the low byte.
- The PE loader binds all 151 imports after module registration.  An import
  with no registered export becomes a synthetic host function that logs
  `unimplemented: import DLL!name` once and returns 0; the startup summary
  lists every unbound import.
- `sab_lookup_export` compares DLL names case-insensitively and treats a
  trailing `.dll` as optional; export names (like Win32 `GetProcAddress`) are
  case-sensitive.
