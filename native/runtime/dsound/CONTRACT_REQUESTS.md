# Contract requests from the DirectSound module

Status: **none required to build or run.** `sab_register_dsound()` is exported
as the contract specifies, and the module only uses `sab/guest.h`.

## Proposed (optional, future): signal a guest event from a bridge

`IDirectSoundBuffer::QueryInterface(IID_IDirectSoundNotify)` and
`IDirectSoundNotify::SetNotificationPositions` are implemented: the request is
validated, stored, and the method returns `DS_OK`. The notification itself is
not delivered, because DirectSound position-notify events are **kernel32 event
handles**. The audio/mixer thread lives outside the guest and the handle table
belongs to `runtime/kernel32`, so this module has no way to call `SetEvent` on
a handle it cannot resolve. It logs
`sab_unimplemented("IDirectSoundNotify::SetNotificationPositions event
signalling")` when a game actually registers positions.

If the game turns out to depend on notify (it polls `GetCurrentPosition` per
the current design, so this is unlikely), the minimal contract addition would
be one kernel32-provided function:

```c
/* Signals the guest event object for `handle` (a value the game received
 * from CreateEventA). Returns false for handles this process does not know.
 * Safe to call from any host thread. Implemented by runtime/kernel32. */
bool sab_kernel32_signal_event(uint32_t handle);
```

The DirectSound side would then call it from the mixer thread when a play
cursor crosses a registered offset (the state is already recorded in
`struct ds_buf.notify_offset/notify_event`), and the audio callback would keep
never calling into guest code, only this host helper.

No local shim is present because the module compiles and is fully tested
without it.
