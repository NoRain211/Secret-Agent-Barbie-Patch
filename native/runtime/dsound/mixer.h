/* Pure PCM mixer used by the DirectSound module.
 *
 * No SDL and no guest memory here: a source is a host byte pointer plus a
 * format and a fractional frame cursor, so the math is unit-testable with
 * synthetic buffers. dsound.c snapshots its buffer state into these
 * structures once per audio callback and copies the cursors back.
 *
 * Output is always interleaved stereo float32 at DS_MIX_OUT_RATE.
 */
#ifndef SAB_DSOUND_MIXER_H
#define SAB_DSOUND_MIXER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DS_MIX_OUT_RATE 44100
#define DS_MIX_OUT_CHANNELS 2

struct ds_mix_fmt {
  uint16_t channels; /* 1 or 2 */
  uint16_t bits;     /* 8 (unsigned) or 16 (signed little-endian) */
};

struct ds_mix_source {
  const uint8_t* data; /* start of the PCM frames in guest memory */
  uint32_t frames;     /* total whole frames in the buffer */
  struct ds_mix_fmt fmt;
  double pos;   /* fractional frame cursor, in [0, frames) */
  double step;  /* source frames consumed per output frame */
  float gain;   /* linear gain applied before panning */
  float pan;    /* -1 = hard left, 0 = centre, +1 = hard right */
  bool looping;
  bool playing;
};

/* DirectSound volume (hundredths of a decibel, 0 = full, -10000 = silence)
 * as a linear gain. */
float ds_mix_volume_gain(int32_t volume);

/* DirectSound pan law: the opposite channel is attenuated linearly in dB
 * over the full 100 dB range, the near channel stays at unity. */
void ds_mix_pan_gains(float pan, float* left, float* right);

/* Adds one source into an already-zeroed stereo float buffer and advances
 * its cursor. A non-looping source that reaches the end sets playing=false
 * and rewinds to 0. Sources with data == NULL, frames == 0 or playing ==
 * false are ignored. */
void ds_mix_add_source(struct ds_mix_source* src, float* out, int frames);

/* Zeroes `out` (frames * 2 floats), mixes every source and returns how many
 * are still playing. */
int ds_mix_run(struct ds_mix_source* const* srcs, int count, float* out, int frames);

#ifdef __cplusplus
}
#endif
#endif
