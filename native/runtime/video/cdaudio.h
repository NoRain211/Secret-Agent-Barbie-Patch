/* CD audio: the game's Red Book music through the MCI "cdaudio" device.
 *
 * There is no CD transport in this runtime.  Ripped PCM WAV files found under
 * SAB_GAME_DIR/Music or SAB_GAME_DIR/CDAudio (TrackNN.wav, case-insensitive,
 * number 1 excluded because it is the data track) stand in for the disc.
 * Playback uses an SDL3 audio stream fed by a host thread that only touches
 * SDL and its own decoded buffer, never guest memory or guest code.
 */
#ifndef SAB_VIDEO_CDAUDIO_H
#define SAB_VIDEO_CDAUDIO_H

#include <stdbool.h>
#include <stdint.h>

struct video_device;

/* Scans SAB_GAME_DIR for ripped tracks.  Clears any previous list.  Returns
 * true when at least one playable track exists. */
bool cd_audio_scan(struct video_device* dev);
void cd_audio_free(struct video_device* dev);

/* Starts playback of the MCI_PLAY range.  `from`/`to` are in the device's MCI
 * time format (TMSF by default).  Returns 0 or an MCI error code. */
uint32_t cd_audio_play(struct video_device* dev, uint32_t from, uint32_t to,
                       bool has_from, bool has_to, bool notify,
                       uint32_t notify_hwnd);
uint32_t cd_audio_stop(struct video_device* dev, bool notify,
                       uint32_t notify_hwnd);
uint32_t cd_audio_pause(struct video_device* dev);
uint32_t cd_audio_resume(struct video_device* dev);

/* Advances completion/notification state.  Called from the MCI dispatcher on
 * the thread that owns the guest, never from the feeder thread. */
void cd_audio_tick(struct video_device* dev);

/* Status helpers. */
uint32_t cd_audio_length_ms(const struct video_device* dev);
uint32_t cd_audio_position_ms(struct video_device* dev);
uint32_t cd_audio_current_track(struct video_device* dev);
uint32_t cd_audio_track_count(const struct video_device* dev);

#endif
