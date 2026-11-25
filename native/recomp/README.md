# native/recomp — static x86-to-C recompiler

This is the pipeline that turns the player's own `SecretAgent.exe` (PE32,
MSVC 6.0, image base `0x00400000`, entry `0x004F8470`) into C sources.  The
generated C implements the guest CPU in terms of `native/runtime/include/sab/
guest.h`: registers are the `g_*` globals, `ebp` is local per generated
function, memory is addressed by 32-bit VAs through `MEM8/16/32`, and calls go
through the runtime's `sab_icall`.

Nothing in this directory contains game bytes or generated output.  The
pipeline reads the player's EXE at run time and writes to `native/gen/`, which
is gitignored.

## Setup

```sh
python3 -m venv native/recomp/.venv
native/recomp/.venv/bin/pip install -r native/recomp/requirements.txt
```

`capstone` disassembles, `pefile` parses the PE headers, and `pytest` runs the
tests.  Python 3.11 or newer.  The recompiler itself runs on the host; the
generated C is built for x86-64 Linux by the core's CMake.

## Run

From the repository root:

```sh
native/recomp/.venv/bin/python -m native.recomp \
    --exe /path/to/SecretAgent.exe \
    --out native/gen \
    --verify
```

`--exe` can be omitted when `SAB_GAME_DIR` points at the game directory.
`--verify` compiles every generated translation unit with
`gcc -std=gnu11 -Wall -Wextra -Werror` against `native/runtime/include` and
reports the result.  `--chunk-size` controls functions per file (default 128);
`--jobs` controls parallel verification.

The command prints the PE summary, function/coverage statistics and the
emitted file count, and writes `gen/manifest.json` with the per-function map
and a JSON copy of the statistics.  The output is derived from the game binary
and is never committed.

## Generated output

| File | Purpose |
| --- | --- |
| `recomp_helpers.h` | helper header copied from `native/recomp/recomp_helpers.h` (registers, sub-registers, EFLAGS helpers, x87/XMM state) |
| `recomp_funcs.h` | prototypes for every generated `sub_XXXXXXXX` |
| `recomp_state.c` | definitions of the x87 stack, control/status word, XMM state and the `sab_rc_ebp` frame bridge |
| `recomp_NNN.c` | the lifted functions, split for parallel builds |
| `func_table.c` | `const struct sab_func_entry sab_recomp_funcs[]` sorted by VA, `sab_recomp_func_count`, `sab_recomp_entry_va` |
| `sources.cmake` | `set(SAB_GEN_SOURCES ...)` with absolute paths of every generated `.c` |

The core's CMake includes `${SAB_GEN_DIR}/sources.cmake` and compiles
`${SAB_GEN_SOURCES}`.  The chunks and headers include each other by quoted
name, so no extra include directory for `gen/` is required; only
`runtime/include` must be on the include path.  `sab_recomp_entry_va` is the
PE `AddressOfEntryPoint` VA, not a hard-coded constant: it is
`0x004F8470` for this EXE.

### Runtime state owned by generated code

`recomp_state.c` defines:

```c
uint32_t sab_rc_ebp;                 /* caller frame for frameless bodies/thunks */
long double sab_rc_fp_stack[8];
int sab_rc_fp_top;
uint16_t sab_rc_fp_cw = 0x027F;      /* Win32 default x87 control word */
uint16_t sab_rc_fp_sw;
sab_rc_xmm sab_rc_xmm_regs[8];
```

x87 state is global because the Win32 ABI returns floats in `st(0)`, and a
callee's result must survive into its caller.  `sab_rc_ebp` is the same idea
for `ebp`: every generated function starts with `uint32_t ebp = sab_rc_ebp`,
publishes `sab_rc_ebp = ebp` before a call or tail jump, and therefore
framework-free bodies and MSVC adjustor/incremental-link thunks see the frame
the hardware would still hold.  The contract's `g_seh_ebp` is published before
and read back after calls to the detected `__SEH_prolog`/`__SEH_epilog`.

## How it works

### Front end (`pe.py`)

`PEImage` parses headers, sections, the entry point, imports and base
relocations with `pefile`; every address it exposes is a **guest VA**
(`0x00400000 + RVA`), never an RVA or a file offset.  Relocation values are
rebased if the file's preferred base is not the guest base.  Reads of a
section's uninitialised tail return zeros, matching the loader.

### Function discovery (`cfg.py`)

The seeds are:

1. the PE entry point;
2. every relocated dword whose value points into `.text` (this is how the
   `.reloc` table makes vtables, callback tables and absolute code pointers
   discoverable);
3. every direct `call` target found while decoding.

A seed is **strong** when it comes from the entry point, from outside `.text`
(a vtable or a function-pointer table), or from a direct call.  A seed that
only appears as a dword inside `.text` is **weak**: it may be a switch-table
arm or another kind of label.  Only strong seeds may cut a function short.
Weak seeds that fall inside another function's decoded instruction stream are
dropped, and the owner re-decodes through them on the next pass; the passes
repeat until the seed set is stable.

Local indexed jumps are followed into their switch tables.  An entry is
accepted when it is a dword table with at least three entries whose values all
point back into the function (or a nearby `.rdata` table), and the table bytes
are recorded as data, not code.  This matters: lifting a switch arm as its own
C function would give it a fresh `ebp` and flags.

A direct branch `jmp`/`jcc` to a target more than 8 KiB away, or to an address
before the function, or leaving a short (≤8-instruction) stub, is treated as a
tail call.  That is the shape of MSVC adjustor thunks and the incremental-link
stubs near the end of `.text`; treating them as local labels made a
five-instruction stub absorb a 60 KiB real function.  The target is added as a
strong seed on the next pass.

Functions whose decoded body is absurdly wide for their instruction count
(a data dword decoding into a handful of branches scattered across the
section) are rejected and reported; the current EXE has none.

### Lifting (`lift.py`)

Every generated function has the form:

```c
void sub_00401000(void)
{
    uint32_t ebp = sab_rc_ebp;
    uint32_t fl = 0x202u;   /* IF and the reserved bit */
    (void)ebp; (void)fl;
    ...
    esp += 4u; return;      /* ret */
}
```

* **Flags are a local `fl` word.**  Every flag-setting instruction calls an
  inline helper that updates the architectural EFLAGS bits (`CF`, `PF`, `AF`,
  `ZF`, `SF`, `OF`, `DF`); every `jcc`/`setcc`/`cmovcc`/`adc`/`sbb` tests it.
  There is no cross-block flag inference, so a branch after a join is always
  correct.  `pushfd`/`popfd`/`lahf`/`sahf` work on the same word.
* **Sub-registers** use `LO8/HI8/LO16` and `SET_LO8/SET_HI8/SET_LO16`, so
  writing `al` preserves the rest of `eax`.
* **Memory** uses `MEM8/16/32` at the computed VA.  `fs:` is
  `g_fs_base + offset`; other segment overrides are ignored in the flat
  guest model.  Unaligned 64-bit and float accesses go through `memcpy`
  helpers.
* **Calls**: a direct call to a generated function is
  `PUSH32(esp, return_va); sub_target();`.  Calls through the IAT, indirect
  calls and indirect tail jumps evaluate the target first (x86 computes the
  operand before the push), push the exact guest return address, and call
  `sab_icall`.  Direct calls to functions that were not emitted also use
  `sab_icall`.  `ret N` adds `4 + N` to `esp`; `retf` is modelled as an
  eight-byte far return.
* **x87** is a global eight-entry `long double` stack with the control word.
  Arithmetic rounds to the precision selected by the control word, stores
  honour the rounding-control bits (including `fistp`/`frndint`), and
  `fcom`/`fucom` publish `C0/C2/C3` for the extremely common
  `fcomp; fnstsw ax; sahf` idiom.  The transcendental set (`fsin`, `fcos`,
  `fpatan`, `fyl2x`, `f2xm1`, `fscale`, `fprem`, `frndint`, ...) maps to
  `libm`; on x86-64 `long double` is the hardware 80-bit type.
* **SSE** is mostly absent from this MSVC 6 image; the common moves, bitwise
  ops and packed arithmetic are modelled with a 128-bit union so a stray
  instruction compiles and behaves.
* **Unsupported instructions** emit `sab_unimplemented("...")`; a decode/lift
  exception is contained to one instruction instead of stubbing a whole
  function.  If a function falls off its end, the generated body logs and
  returns rather than falling into the next C function.
* **Division by zero** is caught in the generated helper and reported with
  `sab_unimplemented` (the hardware would raise `#DE` and let the guest's SEH
  recover; hardware-fault recovery is not modelled yet).  This is listed as a
  limitation in the final report.

## Tests

```sh
native/recomp/.venv/bin/python -m pytest native/recomp/tests
```

The tests build their own PEs and instruction snippets with
`i686-w64-mingw32-gcc` and run the lifted C against a small stub of the
runtime symbols; no game files or display are needed.  The suite covers the PE
parser, integer flags and arithmetic, memory widths, shifts/rotates, bit
operations, string instructions, direct/indirect/tail calls, x87 stack and
rounding behaviour, and an end-to-end synthetic PE with a call graph, a vtable
and a switch table that is emitted and executed.

They are **not registered with CTest**: the top-level `native/CMakeLists.txt`
is owned by the integrator and the test environment for generated output is
Python-only.  Run them with pytest as above.

## Limitations / not verified here

* The full game cannot be linked in this module: the runtime core, bridges and
  executable target are other workstreams.  `--verify` checks that each
  generated translation unit compiles; it does not run the game.
* Hardware exceptions (`#DE`, access violations) are not translated into
  guest SEH.  Only explicit `RaiseException`/`RtlUnwind` paths work through
  the runtime.
* `lcall`/`ljmp`, far returns, port I/O, `cpuid`/`rdtsc` and a few BCD/debug
  instructions are stubs; the real game's discovered code has essentially none
  of them (see the final report).
* The 16-bit address-size prefix is supported as zero-extended 16-bit
  arithmetic but not truncated at 16 bits; the image has a couple of such
  instructions in unreachable/data regions.
* `fnsave`/`frstor` round-trip the control/status words and the 80-bit
  registers in the documented layout; the empty-tag word is not modelled.
  x87 exception flags are not modelled either: masked operations report a
  clean status word, which is what the game's normal arithmetic path sees.
