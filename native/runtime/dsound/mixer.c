/* Pure PCM mixer. See mixer.h. */
#include "mixer.h"

#include <math.h>
#include <string.h>

float ds_mix_volume_gain(int32_t volume) {
  if (volume <= -10000) return 0.0f;
  if (volume >= 0) return 1.0f;
  return powf(10.0f, (float)volume / 2000.0f);
}

void ds_mix_pan_gains(float pan, float* left, float* right) {
  if (pan < -1.0f) pan = -1.0f;
  if (pan > 1.0f) pan = 1.0f;
  /* Same 1/100 dB attenuation scale as the volume, over 100 dB. */
  *left = (pan <= 0.0f) ? 1.0f : ds_mix_volume_gain((int32_t)(-pan * 10000.0f));
  *right = (pan >= 0.0f) ? 1.0f : ds_mix_volume_gain((int32_t)(pan * 10000.0f));
}

static void read_frame(const struct ds_mix_source* s, uint32_t index, float* left, float* right) {
  const uint8_t* p;
  float l, r;

  if (s->fmt.bits == 8) {
    p = s->data + (size_t)index * s->fmt.channels;
    l = ((float)(int)p[0] - 128.0f) * (1.0f / 128.0f);
    if (s->fmt.channels == 1) {
      r = l;
    } else {
      r = ((float)(int)p[1] - 128.0f) * (1.0f / 128.0f);
    }
  } else {
    int16_t sl = 0, sr = 0;
    p = s->data + (size_t)index * s->fmt.channels * 2u;
    memcpy(&sl, p, sizeof sl);
    l = (float)sl * (1.0f / 32768.0f);
    if (s->fmt.channels == 1) {
      r = l;
    } else {
      memcpy(&sr, p + 2, sizeof sr);
      r = (float)sr * (1.0f / 32768.0f);
    }
  }
  *left = l;
  *right = r;
}

void ds_mix_add_source(struct ds_mix_source* s, float* out, int frames) {
  double pos;
  float gl, gr;

  if (s == NULL || !s->playing || s->data == NULL || s->frames == 0 || frames <= 0) return;
  if (!(s->step > 0.0)) s->step = 1.0;

  pos = s->pos;
  if (!(pos >= 0.0)) pos = 0.0;
  ds_mix_pan_gains(s->pan, &gl, &gr);
  gl *= s->gain;
  gr *= s->gain;

  for (int n = 0; n < frames; ++n) {
    uint32_t i0, i1;
    double frac;
    float l0, r0, l1, r1;

    if (pos >= (double)s->frames) {
      if (s->looping) {
        pos = fmod(pos, (double)s->frames);
      } else {
        s->playing = false;
        s->pos = 0.0;
        return;
      }
    }

    i0 = (uint32_t)pos;
    frac = pos - (double)i0;
    i1 = i0 + 1u;
    if (i1 >= s->frames) i1 = s->looping ? 0u : i0;

    read_frame(s, i0, &l0, &r0);
    if (i1 != i0) {
      read_frame(s, i1, &l1, &r1);
      if (frac > 0.0) {
        l0 = (float)(l0 + (l1 - l0) * frac);
        r0 = (float)(r0 + (r1 - r0) * frac);
      }
    }

    out[2 * n + 0] += l0 * gl;
    out[2 * n + 1] += r0 * gr;

    pos += s->step;
  }

  if (pos >= (double)s->frames) {
    if (s->looping) {
      pos = fmod(pos, (double)s->frames);
    } else {
      s->playing = false;
      pos = 0.0;
    }
  }
  s->pos = pos;
}

int ds_mix_run(struct ds_mix_source* const* srcs, int count, float* out, int frames) {
  int active = 0;

  if (frames < 0) frames = 0;
  if (frames > 0) memset(out, 0, (size_t)frames * DS_MIX_OUT_CHANNELS * sizeof(float));
  if (srcs == NULL) return 0;

  for (int i = 0; i < count; ++i) {
    ds_mix_add_source(srcs[i], out, frames);
    /* A source with no sample data can never play, so it does not count. */
    if (srcs[i] != NULL && srcs[i]->playing && srcs[i]->data != NULL && srcs[i]->frames != 0) ++active;
  }
  return active;
}
