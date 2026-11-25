# Contract requests / integration notes

No new declarations in `sab/guest.h` are required.  The recompiler uses the
contract exactly as written.  Two integration points are worth making
explicit to the core:

1. **Generated sources should be compiled with `-fno-strict-aliasing`.**
   `guest.h`'s `MEM8/16/32` macros cast guest VAs to `uint8_t*`/`uint16_t*`/
   `uint32_t*`, and the generated code deliberately accesses the same guest
   bytes at different widths (for example `rep movsd` followed by a byte
   compare).  `--verify` compiles with this flag.  The top-level CMake is
   owned by the integrator, so please add it to the generated/chunk target
   (the whole port can use it harmlessly).

2. **The generated state file must be linked.**  `gen/sources.cmake` lists
   `recomp_state.c` and `func_table.c` along with the chunks; the core must
   compile all entries of `SAB_GEN_SOURCES`.  `recomp_state.c` defines the
   x87/XMM/`sab_rc_ebp` state and exists once per executable.

No local shim is used: every generated TU includes `sab/guest.h` directly, so
the build fails loudly if the contract drifts.

The generated code uses `g_seh_ebp` (declared in `guest.h`) for calls to the
detected `__SEH_prolog`/`__SEH_epilog`, and assumes `sab_icall(va)` preserves
the Win32 callee-saved registers (`ebx`, `esi`, `edi`) just as a normal x86
call would.  That is already implied by the contract, but it is the one
runtime invariant the lifted code silently depends on.
