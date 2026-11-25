# Video module (MCI AVI playback)

Implements `WINMM!mciSendCommandA` for the `avivideo` MCI device: RIFF/AVI
demuxing, Cinepak (`cvid`) decoding, uncompressed DIB frames, PCM / MS ADPCM /
IMA ADPCM audio, and playback through `sab_gfx_present_rgba` + an SDL3 audio
stream.

## Files

| File | Contents |
| --- | --- |
| `mci.c` | MCI constants, guest ABI structs, command dispatch, Windows→host path mapping, `sab_register_video`. |
| `playback.c` / `video_int.h` | device state, frame timing, Cinepak/DIB decode-to-frame, presentation, SDL3 audio feed, blocking and polled playback, weak integration hooks, notification queue. |
| `avi.c` / `avi.h` | RIFF/AVI parser: `hdrl`/`avih`/`strl`/`strh`/`strf`, `movi` (including `LIST rec`), odd padding, `idx1` fallback, BITMAPINFOHEADER/WAVEFORMATEX decoding. |
| `cinepak.c` / `cinepak.h` | Cinepak decoder: strips, V1/V4 codebooks (YUV and grayscale), selective updates, 0x30–0x37 vector chunks, inter-frame codebook/pixel state. |
| `audio.c` / `audio.h` | S16 output for PCM 8/16/24/32-bit, MS ADPCM 4-bit (stereo layout as stored by the game's AVIs), IMA ADPCM. |
| `sab_video_notify.h` | `MM_MCINOTIFY` hand-off hook and drain function (see `CONTRACT_REQUESTS.md`). |
| `mci_defs.h` | MCI command/flag/error constants and 32-bit guest parameter layouts with static asserts. |
| `tests/` | Fake-core unit tests and a small AVI writer. |

## Playback behaviour

* `MCI_PLAY` with `MCI_WAIT` blocks on the calling thread: each frame is
  decoded at the AVI stream rate, presented, audio is fed, and
  `sab_pump_events()` runs every 5 ms so the window stays responsive.
  Escape, Space, Enter or a new mouse click abort playback.
* Without `MCI_WAIT`, `MCI_PLAY` only starts the clock; each subsequent
  `mciSendCommandA` call (in practice `MCI_STATUS_MODE`) decodes and presents
  due frames on the calling thread. No guest code runs on another thread.
* `MCI_NOTIFY` completion is posted through `sab_post_guest_message` (weak
  fallback records it for `sab_video_take_notify`).
* `MCI_OPEN` accepts `MCI_OPEN_TYPE`/`MCI_OPEN_TYPE_ID`,
  `MCI_OPEN_ELEMENT`, `MCI_OPEN_ALIAS`, and the animation open flags. Element
  paths may be `D:\SecretAgent\Video\INTRO.avi`, `C:\...`, `Video\...` or
  relative; the drive and `SecretAgent\` prefix are stripped, and the rest is
  resolved case-insensitively under `$SAB_GAME_DIR` (default `.`). A bare
  filename also falls back to `Video/`.
* Supported commands: OPEN, CLOSE, PLAY, STOP, PAUSE, RESUME, SEEK, STATUS
  (LENGTH, POSITION, MODE, MEDIA_PRESENT, TIME_FORMAT, READY, TRACKS), SET
  (time format: frames or milliseconds), WINDOW, PUT, WHERE, GETDEVCAPS, INFO,
  REALIZE. `cdaudio` opens as a silent stub for the game's CD-audio helper.

## Tests

Internal tests (run by `ctest`):

* `video_avi` — synthetic AVI parsing, odd chunk padding, palette/format
  fields, frame timing, audio chunk timing, malformed input.
* `video_cinepak` — V1 and V4 codebooks, mixed 0x30 vectors, skip bits,
  selective codebooks, grayscale codebooks, strip stacking, truncation.
* `video_audio` — MS ADPCM vectors checked against FFmpeg's decoder output
  (predictors 0 and 3), PCM 8/16-bit, unsupported formats.
* `video_mci` — guest-ABI open/status/set/put/where/play(wait)/seek/
  play(notify)/pause/stop/close, Windows-path mapping and case-insensitive
  lookup, cdaudio stub, SDL dummy audio.
* `video_real` — decodes the first 30 frames and the first audio chunk of
  every cutscene in `$SAB_GAME_DIR/Video`; exits 77 (Skipped) without game
  files. Set `SAB_VIDEO_DUMP=/tmp/frame.ppm` to dump the first INTRO frame as
  PPM (for local inspection only; never commit it).

Local verification during development decoded 200 frames of `INTRO.avi` (and
120 frames of `gigawatt.avi`, `SAend.avi`, `TokyoVid.avi`) bit-exactly
against `ffmpeg`'s Cinepak decoder, and the full INTRO/gigawatt/SAend/
TokyoVid MS ADPCM tracks sample-exactly against `ffmpeg`'s PCM output.
