/* Audio track decoding for AVI playback.
 *
 * Supports the formats used by the game's cutscenes (MS ADPCM 4-bit stereo,
 * PCM 8/16/24/32-bit) and IMA ADPCM for completeness.  Output is always
 * signed 16-bit, interleaved, at the stream's sample rate.
 */
#ifndef SAB_VIDEO_AUDIO_H
#define SAB_VIDEO_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

#include "avi.h"

typedef struct audio_decoder audio_decoder;

audio_decoder* audio_create(const avi_stream* stream);
void audio_destroy(audio_decoder* dec);

bool audio_supported(const avi_stream* stream);
uint32_t audio_channels(const audio_decoder* dec);
uint32_t audio_rate(const audio_decoder* dec);

/* Decodes one AVI audio chunk.  Returns the number of sample frames written
 * and points *pcm at the interleaved S16 data (owned by the decoder, valid
 * until the next call).  Returns 0 for unsupported/empty data. */
uint32_t audio_decode(audio_decoder* dec, const uint8_t* data, uint32_t size,
                      const int16_t** pcm);

#endif
