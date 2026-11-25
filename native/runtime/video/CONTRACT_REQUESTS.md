# Video module: contract requests and integration notes

## 1. `sab_post_guest_message` (required for `MCI_NOTIFY`)

MCI posts `MM_MCINOTIFY` to the window supplied as the command's `dwCallback`
when a command completes. The video module cannot enqueue guest window
messages itself, so it calls this hook (declared in
`native/runtime/video/sab_video_notify.h`):

```c
/* Implemented by runtime/user32, semantics of PostMessageA. */
void sab_post_guest_message(uint32_t hwnd, uint32_t msg,
                            uint32_t wparam, uint32_t lparam);
```

The call made by the video module is:

```c
sab_post_guest_message(hwnd, 0x03B9 /* MM_MCINOTIFY */,
                       status /* MCI_NOTIFY_SUCCESSFUL / _ABORTED */,
                       device_id);
```

Please add the declaration to `runtime/include/sab/gfx.h` (or a new
`runtime/include/sab/messages.h`) and implement it in user32 by appending the
message to the guest window queue exactly as `PostMessageA` would.

Until that exists, `playback.c` defines a weak fallback that records pending
notifications in a small ring; the integrator (or a test) can drain it with:

```c
int sab_video_take_notify(uint32_t* hwnd, uint32_t* wparam, uint32_t* lparam);
```

A strong definition of `sab_post_guest_message` in user32 automatically
replaces the fallback. The module has no other new cross-module requirements:
it calls the existing `sab_gfx_present_rgba` (ddraw) and `sab_pump_events`
(user32) contract functions, both with weak no-op defaults so `sab_video`
builds and tests alone.

## 2. Finding: the game's cutscenes use DirectShow, not MCI

Design/README notes say AVI playback goes through `mciSendCommandA`. That is
not true for this `SecretAgent.exe`. The only references to the
`mciSendCommandA` IAT slot are in the CD-audio helper class (it opens the
`cdaudio` device and sends `MCI_PLAY`/`MCI_STOP`/`MCI_CLOSE`). The movie
player class (`?AVgsMovie@@`, `Source/Video/gsMovies.cpp`) creates an
`AMMultiMediaStream`/DirectShow graph through `ole32!CoCreateInstance` with
the CLSIDs `{BEBE595C-9A6F-11D0-8FDE-00C04FD9189D}`,
`{A35FF56A-9FDA-11D0-8FDF-00C04FD9189D}` and
`{49C47CE5-9BA4-11D0-8212-00C04FC32C45}`.

Consequences:

* This module implements the requested MCI `avivideo` device, plus a silent
  `cdaudio` device so the CD helper works. It will not be reached by the
  game's movie player unless integration routes DirectShow/AMMultiMediaStream
  to this engine (or the movie class is hooked).
* The AVI demuxer, Cinepak decoder and audio decoder are independent of MCI
  and can be reused by an `amstream`/`quartz` bridge; the internal API is in
  `avi.h`, `cinepak.h`, `audio.h` and `video_int.h`.

## 3. MCI constant correction

Win32 defines `MCI_WINDOW` as `0x0841`, not `0x0811` (`0x0811` is
`MCI_BREAK`). `mci.c` uses the header value `0x0841`; `MCI_PUT`/`MCI_WHERE`
are `0x0842`/`0x0843`.
