# Video module: contract requests and integration notes

## 1. `sab_post_guest_message` (resolved)

MCI posts `MM_MCINOTIFY` to the window supplied as the command's `dwCallback`
when a command completes. The declaration now exists in
`runtime/include/sab/gfx.h` and user32 implements it:

```c
/* Implemented by runtime/user32, semantics of PostMessageA. */
void sab_post_guest_message(uint32_t hwnd, uint32_t msg,
                            uint32_t wparam, uint32_t lparam);
```

The calls made by this module are:

```c
sab_post_guest_message(hwnd, 0x03B9 /* MM_MCINOTIFY */,
                       MCI_NOTIFY_SUCCESSFUL / MCI_NOTIFY_ABORTED,
                       device_id);
```

`playback.c` keeps a weak fallback (a small ring drained by
`sab_video_take_notify`) so `sab_video` still links and tests without user32;
the strong user32 definition replaces it in the full runtime.

No further contract change is requested for this.

## 2. DirectShow ownership and the game's IDirectDraw7

`SAB_AMSTREAM!CreateAMMultiMediaStream(riid, ppv)` (stdcall, 8 bytes) is
registered by `sab_register_video()`; kernel32's `CoCreateInstance` already
routes `CLSID_AMMultiMediaStream` to it. No new export or header change is
needed.

`AddMediaStream` receives the game's `IDirectDraw7` (the object at the game's
global `0x9abab0`, created by `DDRAW!DirectDrawCreateEx`). The video stream
creates its sample surface by calling that object's
`IDirectDraw7::CreateSurface` (vtable index 6, `arg_bytes 16`) through
`sab_call_guest`, with a 124-byte guest `DDSURFACEDESC2`:

```c
DDSURFACEDESC2 d = {0};
d.dwSize = 124;
d.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
d.dwWidth = movie_width;
d.dwHeight = movie_height;
/* RGB565: masks F800/07E0/001F, 16 bpp */
d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
ddraw7->CreateSurface(&d, &surface, NULL);
```

The resulting surface is a normal ddraw surface, so the game's `Blt` and the
module's `sab_surface_from_guest`/`SAB_SYNC_CPU_NEWER` hand-off work
unchanged. This deliberately avoids adding a surface-creation function to
`gfx.h`. `sab_video` provides a weak `sab_surface_from_guest` fallback so its
unit tests can use a fake surface.

Dependency note for the integrator: `sab_video` calls `sab_call_guest` on a
ddraw object, but does not link `sab_ddraw`; the executable already links both.

## 3. Finding: the game's cutscenes use DirectShow, not MCI

The design/README notes said AVI playback goes through `mciSendCommandA`. That
is not true for this `SecretAgent.exe`. The only references to the
`mciSendCommandA` IAT slot are in the CD-audio helper class (it opens the
`cdaudio` device and sends `MCI_PLAY`/`MCI_STOP`/`MCI_CLOSE`). The movie
player class (`?AVgsMovie@@`, `Source/Video/gsMovies.cpp`) creates an
`AMMultiMediaStream` through `ole32!CoCreateInstance`. The runtime now
implements that path in `amstream.c`; the MCI `avivideo` device remains as a
tested fallback.

## 4. MCI constant correction

Win32 defines `MCI_WINDOW` as `0x0841`, not `0x0811` (`0x0811` is
`MCI_BREAK`). `mci.c` uses the header value `0x0841`; `MCI_PUT`/`MCI_WHERE`
are `0x0842`/`0x0843`.

## 5. Observation: the movie class leaks interface references

The disassembled player never `Release`s the `IAMMultiMediaStream`, video
stream, sample or surface between movies; it overwrites its fields. The
runtime therefore frees the decoded AVI/audio resources of earlier stopped
streams when a new `OpenFile` arrives, and keeps 128 stream slots / 256
sample slots so a whole game session cannot exhaust them. Sample surfaces
created through ddraw are owned by ddraw and are not force-released.
