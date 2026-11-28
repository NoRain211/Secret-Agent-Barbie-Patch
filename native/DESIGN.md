# Native Linux port: design and contract

Goal: run *Secret Agent Barbie* (2001) as a native 64-bit Linux program with
no Wine. The game's 32-bit x86 code is **statically recompiled to C** from the
player's own `SecretAgent.exe`, and linked against a **host runtime** that
implements the Win32 and DirectX 7 APIs the game uses on SDL3 and OpenGL 3.3.

Read this whole file before writing code. `runtime/include/sab/guest.h` and
`runtime/include/sab/gfx.h` are the binding contract between modules.

## Rules for every contributor

1. **Never commit game data or anything derived from it.** That includes
   bytes of `SecretAgent.exe`, recompiled C output, extracted assets, saves,
   and logs containing disassembly. Generated code goes under a `build*/` or
   `gen/` directory that is gitignored. Recompilation runs on the player's
   machine against their own copy.
2. **Stay in your directory.** Each workstream owns one directory (table
   below). Do not edit the contract headers, the top-level `CMakeLists.txt`,
   or another module. If the contract is missing something you need, write
   the request in `native/runtime/<module>/CONTRACT_REQUESTS.md` (or
   `native/recomp/CONTRACT_REQUESTS.md`) with the exact declaration you
   propose, then code against your proposal behind a local shim so your work
   still builds.
3. **Build and test what you write.** Every module builds with the top-level
   CMake and has unit tests registered with `add_test` that run without game
   files and without a display (use `SDL_VIDEODRIVER=dummy` /
   `SDL_AUDIODRIVER=dummy` or test pure logic). Runtime modules link their
   tests against `sab_fake_core` (`runtime/testsupport`, header
   `sab/testsupport.h`), which provides guest memory, the allocator, the
   export and COM registries and `sab_test_call`/`sab_test_com_call`, so they
   build before the real core lands. Tests run with
   `cmake -S native -B native/build -G Ninja && cmake --build native/build && ctest --test-dir native/build --output-on-failure`.
4. **Commit on your branch** in small commits with clear messages (no
   attribution trailers). Do not push and do not open pull requests; the
   integrator merges branches.
5. **Report honestly.** End with what is implemented, what is stubbed (and
   logs `sab_unimplemented`), what the tests cover, and what you could not
   verify.

## Layout and ownership

| Directory | Owner workstream | Provides |
| --- | --- | --- |
| `recomp/` | recompiler | Python pipeline: PE32 parser, function discovery, lifter to C, `func_table.c` |
| `runtime/core/` | core | guest memory, PE image loading, stack/heap, `sab_icall` dispatcher, host-function and export registry, COM helper, TEB/SEH, logging, `main()`, the executable target, stub func table |
| `runtime/kernel32/` | kernel32 | KERNEL32, ADVAPI32 (registry), WINMM `timeGetTime`, OLE32 |
| `runtime/user32/` | user32 | USER32 (SDL window, message queue, WndProc calls), GDI32 (fonts, DIB sections, text) |
| `runtime/ddraw/` | ddraw | DirectDraw 7, surfaces, GL context, presentation (`gfx.h` surface API) |
| `runtime/d3d/` | d3d | Direct3D 7 device on OpenGL 3.3 core |
| `runtime/dsound/` | dsound | DirectSound on SDL3 audio |
| `runtime/video/` | video | AVI parser, Cinepak decoder, audio decoding; DirectShow `AMMultiMediaStream` for cutscenes; WINMM `mciSendCommandA` for CD audio |
| `runtime/dinput/` | dinput | DirectInput 7 keyboard, mouse and joystick on SDL3 |

## The game binary

`SecretAgent.exe` v1.0.0.1, MSVC 6.0, 32-bit GUI program.

| | |
| --- | --- |
| Image base | `0x00400000`, SizeOfImage `0x5D2000`, has `.reloc` |
| Entry point | VA `0x004F8470` (CRT `WinMainCRTStartup`) |
| Sections | `.text 0x401000` (0x143892), `.rdata 0x545000`, `.data 0x56A000`, `.rsrc 0x9AF000`, `.reloc 0x9B3000` |
| Threads | single-threaded: no `CreateThread` import |
| Imports | 151 functions, listed in `native/imports.txt` (DSOUND ordinal 1 is `DirectSoundCreate`) |
| Dynamic loads | `LoadLibraryA` + `GetProcAddress` (answered from the export registry) |
| Video | AVI (Cinepak) cutscenes through DirectShow: one `CoCreateInstance(CLSID_AMMultiMediaStream)` at VA `0x49537D`; on failure the game abandons that playback |
| CD audio | `mciSendCommandA` at VAs `0x5302C5`–`0x53034C` opens device type `cdaudio` (Red Book music tracks): MCI_OPEN, MCI_PLAY, MCI_STOP, MCI_CLOSE |
| Text | GDI: `CreateFontA`, `TextOutW`, `GetTextExtentPoint32W` into a `CreateDIBSection` |

A clean copy of the game for local testing is at
`/home/norain/code/Barbie-Secret-Agent-Win-11-Patch/game-files/`
(`SecretAgent.exe`, `Pak/`, `Video/`, `Gigawatt.bin`). Read it; never modify
or copy it into the repository. The runtime takes the game directory from
`SAB_GAME_DIR` (default: the executable's directory).

Reverse-engineering notes from the existing patch: `../REVERSING.md`,
`../TECHNICAL.md`, and the shim sources in `../shim-dll/src/` (registry
defaults and CD-ROM handling in `main.c`, SDL3 gamepad mapping in
`dinput_main.c`, widescreen and menu signatures).

## Guest machine model

Follows the xboxrecomp toolkit (`/home/norain/code/xboxrecomp`, MIT; read
`docs/technical/register-model.md`, `memory-layout.md`,
`kernel-replacement.md`, `indirect-calls.md`, `seh-handling.md`). Read it,
do not modify it; vendor code you reuse into this repository with its MIT
notice added to `../THIRD_PARTY_NOTICES.md` by the integrator (note it in
your report).

- Registers are globals `g_eax … g_esp`; `ebp` is a local in each generated
  function; `g_seh_ebp` bridges `__SEH_prolog`.
- C++ `catch`: MSVC compiles a catch block as a funclet ending `mov eax,
  <resume>; ret`, and the CRT's `_JumpToContinuation` then jumps to `<resume>`
  inside the function that holds the `try`. The recompiler makes each resume
  address a label of its owner (not a function), gives the owner a host
  `setjmp` (`SAB_SEH_TRY`) with a switch over its labels, binds it after the
  `__EH_prolog` call and leaves it at every return, and replaces
  `_JumpToContinuation` with a host routine that calls `sab_seh_resume_to`.
- Guest memory is a 4 GiB `mmap` reservation (`PROT_NONE`), with regions
  committed as needed. A guest pointer is a `uint32_t` VA; host code converts
  with `SAB_PTR`/`SAB_G2H` and `SAB_H2G`.
- FS: `g_fs_base` is the VA of the TEB. Generated code reads `fs:[n]` as
  `MEM32(g_fs_base + n)`. TEB fields used by MSVC 6 CRT/SEH: `0x00`
  exception list, `0x04`/`0x08` stack base/limit, `0x18` self, `0x2C` TLS
  pointer, `0x30` PEB.

### Guest memory map

| VA range | Use |
| --- | --- |
| `0x00000000–0x0000FFFF` | never committed (null-pointer guard) |
| `0x00010000–0x00010FFF` | TEB |
| `0x00011000–0x00011FFF` | PEB, process parameters, command line and environment strings |
| `0x00400000–0x009D1FFF` | PE image, sections loaded from the player's EXE at their VAs |
| `0x01000000–0x017FFFFF` | main stack (8 MiB); initial `g_esp = 0x017FFFF0` |
| `0x02000000–0x3FFFFFFF` | guest heap: `sab_guest_alloc`, Heap*/Virtual*/Global* APIs, COM objects |
| `0x40000000–0x4FFFFFFF` | file mappings (`MapViewOfFile`) |
| `0xFE000000–0xFEFFFFFF` | synthetic VAs of host functions (`sab_register_host_fn`), 16 bytes apart, never dereferenced |

## Calls

- **Guest → guest:** generated C calls generated C directly; indirect calls
  and calls through the IAT go through `sab_icall(va)`, which looks up
  recompiled functions first, then host functions.
- **IAT binding:** at startup core walks the PE import table and writes
  `sab_lookup_export(dll, name, ordinal)` into each IAT slot, so
  `call dword ptr [IAT]` reaches `sab_icall` with a synthetic VA.
- **Guest → host (bridges):** the dispatcher pops the return address, runs
  the bridge (`ARG(n)` reads stack argument n), then pops `arg_bytes`, i.e.
  it behaves exactly like the callee's `ret N`. Results go in `g_eax`
  (`g_edx:g_eax` for 64-bit). Volatile registers `ecx`/`edx` may be
  clobbered; `ebx`/`esi`/`edi` must be preserved.
- **Host → guest (callbacks):** `sab_call_guest(va, n, args)`, used for the
  window procedure, enumeration callbacks, and `RtlUnwind`/SEH handlers.
- **COM:** objects live in guest memory; the first dword is a vtable of
  synthetic VAs (`sab_com_new`). Methods are stdcall with `this` as `ARG(0)`,
  so `arg_bytes = 4 * (params + 1)`. Host state hangs off the object's extra
  bytes (store a handle or index there, not a host pointer).
- **Cross-module creation exports:** modules reach objects owned by other
  modules only through the export registry. `SAB_D3D!CreateDirect3D7(ddraw,
  ppv)` (8 bytes) is called by ddraw for `IID_IDirect3D7`;
  `SAB_AMSTREAM!CreateAMMultiMediaStream(riid, ppv)` (8 bytes) is called by
  kernel32's `CoCreateInstance` for `CLSID_AMMultiMediaStream`. Both write the
  new interface pointer to `ppv` and return an HRESULT.
- **Strings:** the game is ANSI (code page 1252) with a few `W` calls; host
  code converts with explicit helpers.

## Graphics, input and audio

- One SDL window, created by user32 on `CreateWindowExA`. The game runs in a
  640x480x16 display mode; the window shows it scaled with the aspect ratio
  kept (widescreen comes later, see Roadmap).
- ddraw owns the GL 3.3 core context and every surface (`gfx.h`). Surfaces
  keep a host pixel copy plus a lazily created GL texture, synchronized by
  `sab_surface_upload`/`download`. d3d renders into surfaces through
  `sab_surface_bind_render_target`. `Flip` on the primary presents.
- GL functions come from `<GL/gl.h>`/`<GL/glext.h>` with
  `GL_GLEXT_PROTOTYPES` (Mesa exports them), linked through `OpenGL::GL`.
- dinput reads SDL3 keyboard, mouse (relative motion) and gamepad state;
  user32 owns the SDL event pump and forwards events to dinput through a
  function dinput provides (put the declaration in your CONTRACT_REQUESTS).
- dsound mixes buffers into one SDL3 audio stream; video plays its audio
  track through SDL3 as well.

## Roadmap

1. **This phase:** recompiler output that compiles, runtime modules with unit
   tests, the executable boots the recompiled CRT entry point.
2. Integration: boot to the main menu, then gameplay, comparing against the
   game under Wine.
3. Port the patch features (widescreen, Hor+ FOV, proportional UI, cursor and
   Alt+Tab fixes) from memory patches to function hooks on the recompiled
   code, and an installer step that recompiles the player's EXE.
