# Contract requests: kernel32

## Page-granular guest memory (core)

`HeapAlloc`/`VirtualAlloc`/`IsBadReadPtr` need page-granular reserve/commit on
the guest address space. This module calls the following functions through
weak references (it still builds and tests against `sab_fake_core` when core
has not defined them):

```c
/* Reserve `size` bytes of guest address space. `size` is rounded up to 4 KiB.
 * When `hint` is non-zero it is a page-aligned, 64 KiB-aligned preferred base
 * that must be honoured exactly; 0 lets the allocator choose. Returns the
 * base VA, or 0 on failure. Reservations live in 0x02000000-0x3FFFFFFF. */
uint32_t sab_guest_reserve(uint32_t size, uint32_t hint);

/* Commit `size` bytes starting at `va` (rounded to pages) inside a
 * reservation. Newly committed pages read as zero. Returns false if the range
 * is not fully reserved or already committed. */
bool sab_guest_commit(uint32_t va, uint32_t size);

/* Decommit `size` bytes (rounded to pages) inside a reservation, keeping the
 * reservation. `size == 0` means "to the end of the reservation". */
bool sab_guest_decommit(uint32_t va, uint32_t size);

/* Release a whole reservation. `va` must be the base returned by
 * sab_guest_reserve. */
bool sab_guest_release(uint32_t va);

/* True when every byte in [va, va + size) is committed. Used by
 * IsBadReadPtr/IsBadWritePtr. */
bool sab_guest_is_committed(uint32_t va, uint32_t size);
```

Proposed placement: `runtime/include/sab/guest.h` (or a `sab/mem.h` included
from it) next to `sab_guest_alloc`. The names match the weak declarations in
`runtime/kernel32/heap.c`, so defining them in core automatically switches
HeapAlloc/VirtualAlloc to the real page map.

We do not need `sab_guest_realloc`/`sab_guest_usable_size`: HeapAlloc keeps a
16-byte header in front of every block for size queries and reallocation.

## Game directory setter (already provided here)

`runtime/kernel32/sab_kernel32.h`:

```c
void sab_kernel32_set_game_dir(const char* host_dir);
```

Core should call this after resolving the game directory (or simply set
`SAB_GAME_DIR` before `sab_register_kernel32`; the module also reads it
lazily). Passing NULL restores the environment/default behaviour.

## DirectShow class for the video module

The only `CoCreateInstance` the game performs is
`CLSID_AMMultiMediaStream` with `IID_IAMMultiMediaStream`
(`{49C47CE5-9BA4-11D0-8212-00C04FC32C45}` /
`{BEBE595C-9A6F-11D0-8FDE-00C04FD9189D}`), not a DirectDraw/DirectSound
class. This module routes it to `AMSTREAM.DLL!DllGetClassObject` if some
module registers that export; otherwise it returns
`REGDB_E_CLASSNOTREG`, which the game's movie class handles (it falls back to
its MCI path). If video later implements the DirectShow stream object,
registering that export is enough to make `CoCreateInstance` reach it with
`(rclsid, riid, ppv)`.
