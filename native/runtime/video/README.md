# Video module: DirectShow cutscenes, MCI and CD audio

This module owns three things:

1. **Cutscene playback through DirectShow** (`SAB_AMSTREAM`): the game's
   `?AVgsMovie@@` class creates an `AMMultiMediaStream` through
   `CoCreateInstance(CLSID_AMMultiMediaStream)` and renders the AVI video into
   a DirectDraw surface. `amstream.c` implements exactly the interfaces that
   class uses, backed by the existing AVI demuxer, Cinepak decoder and audio
   decoders.
2. **WINMM `mciSendCommandA`**: an `avivideo` device (kept from the earlier
   workstream; the game does not use it) and the `cdaudio` device for Red Book
   music.
3. The AVI/Cinepak/PCM/ADPCM decoding libraries shared by both paths.

## Files

| File | Contents |
| --- | --- |
| `amstream.c` | `SAB_AMSTREAM!CreateAMMultiMediaStream`, `IAMMultiMediaStream`, `IMultiMediaStream`, `IDirectDrawMediaStream`, `IDirectDrawStreamSample`, `IStreamSample` and a default-renderer `IAudioMediaStream`. Presentation clock, frame-to-surface conversion, SDL3 audio. |
| `mci.c` | MCI constants/guest ABI, command dispatch, `sab_register_video`. |
| `cdaudio.c` / `cdaudio.h` | Ripped-CD discovery, PCM WAV parsing, SDL3 playback with a host feeder thread, `MM_MCINOTIFY`. |
| `playback.c` / `video_int.h` | MCI device state, AVI frame timing, blocking/polled playback, notification fallback queue. |
| `paths.c` / `paths.h` | Guest ANSI/UTF-16 string reads and case-insensitive Windows→host path mapping under `SAB_GAME_DIR`. |
| `frame_decode.c` / `frame_decode.h` | One AVI chunk → RGBA8888 (Cinepak or uncompressed DIB), shared by MCI and DirectShow. |
| `avi.c` / `avi.h` | RIFF/AVI parser. |
| `cinepak.c` / `cinepak.h` | Cinepak decoder. |
| `audio.c` / `audio.h` | S16 output for PCM 8/16/24/32-bit, MS ADPCM, IMA ADPCM. |
| `mci_defs.h` | MCI constants and 32-bit guest structures with static asserts. |
| `sab_video_notify.h` | `MM_MCINOTIFY` hand-off hook. |
| `tests/` | Fake-core unit tests, synthetic AVI/WAV writers, game-file tests. |

## DirectShow: what the game calls

Disassembling the movie class (VA `0x4952f0`, starting at the
`CoCreateInstance` call at `0x49537d`) shows this exact sequence. All of it is
implemented:

```
CoCreateInstance(CLSID_AMMultiMediaStream {49C47CE5-...},
                 NULL, CLSCTX_INPROC_SERVER,
                 IID_IAMMultiMediaStream {BEBE595C-...}, &stream)
stream->Initialize(STREAMTYPE_READ, 0, NULL)                // vtable +0x30
stream->AddMediaStream(ddraw7, &MSPID_PrimaryVideo, 0, NULL) // +0x3c
stream->AddMediaStream(NULL, &MSPID_PrimaryAudio,
                       AMMSF_ADDDEFAULTRENDERER, NULL)      // +0x3c
stream->OpenFile(L"D:\\...\\Video\\INTRO.AVI", 0)           // +0x40
stream->GetMediaStream(&MSPID_PrimaryVideo, &video)         // +0x10
video->AllocateSample(0, &sample)                           // +0x18
sample->QueryInterface(IID_IDirectDrawStreamSample, ...)    // +0x00
sample->GetSurface(&surface, NULL)                          // +0x20
surface->QueryInterface(IID_IDirectDrawSurface7, ...)       // +0x00
stream->SetState(STREAMSTATE_RUN)                           // +0x1c
sample->Update(0, NULL, NULL, 0)                            // first frame
loop { Blt(surface, ...); input; sample->Update(0, NULL, NULL, 0); }
stream->SetState(STREAMSTATE_STOP)
if (hr != MS_S_ENDOFSTREAM) error
```

How each piece behaves:

* `AddMediaStream` for video stores the game's `IDirectDraw7`. On
  `AllocateSample` the video stride object creates the offscreen surface by
  calling `IDirectDraw7::CreateSurface` (vtable index 6) with a
  `DDSURFACEDESC2` of the AVI dimensions in RGB565. That is exactly what
  DirectShow's DirectDraw renderer does, so the sample surface is a real ddraw
  surface that the game can `Blt` from. `CreateSample(surface, rect, ...)`
  uses a caller-supplied surface instead.
* `OpenFile` maps the UTF-16 Windows path onto `SAB_GAME_DIR` with the same
  case-insensitive rules as MCI (drive, `SecretAgent\` prefix, `Video\` and a
  bare-filename fallback are all accepted). The AVI is opened by `avi.c`;
  Cinepak or uncompressed DIB frames are decoded, and the audio track is
  decoded only when `AMMSF_ADDDEFAULTRENDERER` was requested.
* `SetState(RUN)` starts the presentation clock. Each `Update` waits until
  frame *n*'s presentation time (n × frame period) has elapsed, decodes it,
  converts RGBA8888 to the surface's `sab_pixel_format` inside the sample
  rect (nearest-neighbour if the rect size differs), sets
  `SAB_SYNC_CPU_NEWER`, and returns `S_OK`. After the last frame the next
  `Update` returns `MS_S_ENDOFSTREAM`; the game then stops the stream. No
  host-side skip keys are added: the game reads input and calls `SetState`
  itself.
* Audio is fed from the same clock into an SDL3 audio stream, on the thread
  that calls `Update`, never from an audio callback. `SetState(RUN/STOP)`
  resumes/pauses it.
* `GetTime`, `GetDuration`, `Seek`, `GetState`, `GetInformation`,
  `EnumMediaStreams`, `GetMediaStream`, `GetFormat`, `SetFormat`,
  `GetDirectDraw`, `SetDirectDraw`, `GetSampleTimes`, `SetSampleTimes`,
  `GetSurface`, `SetRect` and `CompletionStatus` are implemented.
  `GetFilterGraph`, `GetFilter`, `OpenMoniker`, `Render`,
  `GetEndOfStreamEventHandle`, `SetSameFormat`, `CreateSharedSample` and the
  audio-sample APIs log through `sab_unimplemented()` and return `E_NOTIMPL`.
  `SSUPDATE_ASYNC` completes synchronously (and signals `hEvent` when
  kernel32 provides `SetEvent`); `SSUPDATE_CONTINUOUS` loops at end of stream.

Guest objects contain no host pointers: the dword after the vtable is the
reference count and the next is a slot index into the module's static tables.

## CD audio

The game's CD helper opens MCI device type `cdaudio` and sends
`MCI_OPEN`/`MCI_PLAY`/`MCI_STOP`/`MCI_CLOSE` (VAs `0x5302a0`–`0x53034c`).
`MCI_PLAY` carries `MCI_NOTIFY|MCI_FROM`; the `dwFrom` value is TMSF, whose low
byte is the track number.

There is no CD transport. Ripped tracks stand in for the disc:

* Look in `$SAB_GAME_DIR/Music/` first, then `$SAB_GAME_DIR/CDAudio/`
  (directory names matched case-insensitively).
* Track files are `TrackNN.wav` / `trackNN.wav` (case-insensitive, 1–3
  digits), where `NN` is the track number **as on the disc**.
* Track 1 is the data track and is ignored: rip the audio tracks starting at
  `Track02.wav`.
* Only PCM WAV is accepted (8/16/24/32-bit, mono or stereo; WAVEFORMATEXTENSIBLE
  with a PCM subformat is supported). The file is streamed, converted to S16,
  and played through an SDL3 audio stream by a host feeder thread that never
  touches guest memory. All selected tracks should share one sample rate and
  channel count (as a real disc does); the first track's format configures the
  stream.
* `MCI_PLAY` from track N plays tracks N…end (or up to `MCI_TO` when given).
  Completion posts `MM_MCINOTIFY` (0x3B9) with `MCI_NOTIFY_SUCCESSFUL` through
  `sab_post_guest_message` when `MCI_NOTIFY` was requested with a window. The
  completion is observed on the thread that owns the guest (the next MCI call
  or `sab_pump_events` iteration); the game itself passes a NULL callback, so
  it never relies on the message.
* Without track files the device opens but reports no media:
  `MCI_STATUS_MEDIA_PRESENT` is 0, `MCI_STATUS_NUMBER_OF_TRACKS` is 0 and
  `MCI_PLAY` returns `MCIERR_HARDWARE`. The game carries on silently.

`MCI_STATUS` supports LENGTH, POSITION, MODE, MEDIA_PRESENT, TIME_FORMAT,
READY, NUMBER_OF_TRACKS and CURRENT_TRACK; both milliseconds and TMSF time
formats are accepted.

## MCI `avivideo`

The earlier AVI MCI device is still present (`MCI_OPEN_TYPE=avivideo`,
`MCI_PLAY` with `MCI_WAIT` or polling, seek/pause/status/window/put/where). The
game does not use it; its tests are kept so the engine remains usable and
tested. It shares `frame_decode.c` with the DirectShow path.

## Tests

Headless tests (`ctest`), no game files:

* `video_avi` — synthetic AVI parsing, padding, indexes, timing.
* `video_cinepak` — codebooks, vectors, selective updates, de-grayscale.
* `video_audio` — MS ADPCM vectors from FFmpeg, PCM widths, IMA.
* `video_mci` — MCI guest ABI, playback modes, path mapping, CD audio with
  and without `Music/TrackNN.wav`, `MM_MCINOTIFY`, no-media error.
* `video_amstream` — creation export (known/unknown IIDs), vtable extents,
  the game's full call sequence, `DDSURFACEDESC2` request for the sample
  surface, frame timing at 100 fps, RGB565 pixels, sample times, seek,
  end-of-stream, `CreateSample` with rect, reference counting.
* `video_amstream_ddraw` — the same stream against the real `sab_ddraw`
  module: `IDirectDraw7::CreateSurface`, RGB565 conversion, `SAB_SYNC_CPU_NEWER`.
* `video_amstream_ole` — `OLE32!CoCreateInstance(CLSID_AMMultiMediaStream)`
  routes through the export registry to `SAB_AMSTREAM`.

Game-file tests (skip with exit 77 when `SAB_GAME_DIR` is unset):

* `video_real` — first frames and audio chunks of every cutscene.
* `video_real_amstream` — opens `Video/INTRO.avi` through the DirectShow
  path, compares the first frame's RGB565 pixels with a direct Cinepak
  decode, advances ten frames and checks that frames change.

Earlier local verification decoded 200 frames of `INTRO.avi` (120 of
`gigawatt.avi`, `SAend.avi`, `TokyoVid.avi`) bit-exactly against FFmpeg and
matched the full MS ADPCM tracks sample-exactly.
