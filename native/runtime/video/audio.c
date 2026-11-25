#include "audio.h"

#include <stdlib.h>
#include <string.h>

struct audio_decoder {
  uint16_t format_tag;
  uint16_t channels;
  uint16_t bits_per_sample;
  uint16_t block_align;
  uint32_t rate;
  uint16_t samples_per_block;
  uint16_t num_coef;
  int16_t coef[7][2];
  int16_t* pcm;
  size_t pcm_cap; /* bytes */
};

static const int ms_adapt[16] = {230, 230, 230, 230, 307, 409, 512, 614,
                                 768, 614, 512, 409, 307, 230, 230, 230};

static const int16_t ms_coef_default[7][2] = {{256, 0},  {512, -256}, {0, 0},
                                              {192, 64}, {240, 0},   {460, -208},
                                              {392, -232}};

/* IMA/DVI step and index tables. */
static const int ima_index[16] = {-1, -1, -1, -1, 2, 4, 6, 8,
                                  -1, -1, -1, -1, 2, 4, 6, 8};
static const int16_t ima_step_table[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,
    19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
    876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
    5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

static int16_t clamp16(int v) {
  if (v < -32768) return -32768;
  if (v > 32767) return 32767;
  return (int16_t)v;
}

static uint16_t rd16(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static bool ensure_pcm(audio_decoder* dec, size_t bytes) {
  if (bytes <= dec->pcm_cap) return true;
  size_t next = dec->pcm_cap ? dec->pcm_cap : 4096;
  while (next < bytes) {
    if (next > ((size_t)-1) / 2) return false;
    next *= 2;
  }
  int16_t* grown = realloc(dec->pcm, next);
  if (!grown) return false;
  dec->pcm = grown;
  dec->pcm_cap = next;
  return true;
}

bool audio_supported(const avi_stream* stream) {
  if (!stream || !stream->present || stream->channels == 0 ||
      stream->channels > 2)
    return false;
  switch (stream->format_tag) {
    case 1:
      return stream->bits_per_sample == 8 ||
             stream->bits_per_sample == 16 ||
             stream->bits_per_sample == 24 ||
             stream->bits_per_sample == 32;
    case 2:
      return stream->block_align > 7u * stream->channels;
    case 0x11:
      return stream->block_align > 4u * stream->channels;
    default:
      return false;
  }
}

audio_decoder* audio_create(const avi_stream* stream) {
  if (!audio_supported(stream)) return NULL;
  audio_decoder* dec = calloc(1, sizeof(*dec));
  if (!dec) return NULL;
  dec->format_tag = stream->format_tag;
  dec->channels = stream->channels;
  dec->bits_per_sample = stream->bits_per_sample;
  dec->block_align = stream->block_align;
  dec->rate = stream->sample_rate;
  dec->samples_per_block = stream->samples_per_block;
  dec->num_coef = stream->num_coef;
  memcpy(dec->coef, stream->coef, sizeof(dec->coef));
  if (stream->format_tag == 2) {
    if (dec->num_coef < 1) {
      dec->num_coef = 7;
      memcpy(dec->coef, ms_coef_default, sizeof(dec->coef));
    } else if (dec->num_coef > 7) {
      dec->num_coef = 7;
    }
    if (dec->samples_per_block == 0 && dec->block_align >
                                           7u * dec->channels) {
      if (dec->channels == 2)
        dec->samples_per_block = (uint16_t)(2u + dec->block_align -
                                            7u * dec->channels);
      else
        dec->samples_per_block =
            (uint16_t)(2u + 2u * (dec->block_align - 7u * dec->channels));
    }
  } else if (stream->format_tag == 0x11) {
    if (dec->samples_per_block == 0)
      dec->samples_per_block =
          (uint16_t)(((dec->block_align - 4u * dec->channels) * 2u) /
                         dec->channels +
                     1u);
  }
  return dec;
}

void audio_destroy(audio_decoder* dec) {
  if (!dec) return;
  free(dec->pcm);
  free(dec);
}

uint32_t audio_channels(const audio_decoder* dec) {
  return dec ? dec->channels : 0;
}

uint32_t audio_rate(const audio_decoder* dec) { return dec ? dec->rate : 0; }

/* One channel of MS ADPCM state. */
typedef struct {
  int predictor;
  int delta;
  int16_t s1, s2;
} ms_state;

static int16_t ms_step(ms_state* st, int nibble, const int16_t coef[][2]) {
  int pred = st->predictor;
  int base = ((int)st->s1 * coef[pred][0] + (int)st->s2 * coef[pred][1]) / 256;
  int sample = base + nibble * st->delta;
  st->delta = (st->delta * ms_adapt[nibble & 15]) >> 8;
  if (st->delta < 16) st->delta = 16;
  st->s2 = st->s1;
  st->s1 = clamp16(sample);
  return st->s1;
}

static uint32_t decode_ms(audio_decoder* dec, const uint8_t* data,
                          uint32_t size) {
  uint32_t channels = dec->channels;
  size_t header = 7u * channels;
  uint32_t block_align = dec->block_align;
  uint32_t spb = dec->samples_per_block;
  if (block_align < header || spb < 2) return 0;
  uint32_t blocks = size / block_align;
  if (blocks == 0) return 0;
  size_t total_frames = (size_t)blocks * spb;
  size_t total_samples = total_frames * channels;
  if (total_samples > ((size_t)-1) / sizeof(int16_t)) return 0;
  if (!ensure_pcm(dec, total_samples * sizeof(int16_t))) return 0;

  int16_t* out = dec->pcm;
  for (uint32_t b = 0; b < blocks; ++b) {
    const uint8_t* blk = data + (size_t)b * block_align;
    ms_state st[2];
    for (uint32_t c = 0; c < channels; ++c) {
      st[c].predictor = blk[c];
      if (st[c].predictor >= (int)dec->num_coef) st[c].predictor = 0;
      st[c].delta = rd16(blk + channels + 2u * c);
      st[c].s1 = (int16_t)rd16(blk + 3u * channels + 2u * c);
      st[c].s2 = (int16_t)rd16(blk + 5u * channels + 2u * c);
    }
    /* The two samples in the header are the block's first two frames. */
    for (uint32_t c = 0; c < channels; ++c) *out++ = st[c].s2;
    for (uint32_t c = 0; c < channels; ++c) *out++ = st[c].s1;

    const uint8_t* p = blk + header;
    const uint8_t* end = blk + block_align;
    uint32_t frames_done = 2;
    if (channels == 2) {
      while (p < end && frames_done < spb) {
        uint8_t v = *p++;
        int n0 = (v >> 4) & 15;
        int n1 = v & 15;
        if (n0 >= 8) n0 -= 16;
        if (n1 >= 8) n1 -= 16;
        *out++ = ms_step(&st[0], n0, dec->coef);
        *out++ = ms_step(&st[1], n1, dec->coef);
        frames_done++;
      }
    } else {
      while (p < end && frames_done < spb) {
        uint8_t v = *p++;
        int n0 = (v >> 4) & 15;
        int n1 = v & 15;
        if (n0 >= 8) n0 -= 16;
        if (n1 >= 8) n1 -= 16;
        *out++ = ms_step(&st[0], n0, dec->coef);
        frames_done++;
        if (frames_done < spb) {
          *out++ = ms_step(&st[0], n1, dec->coef);
          frames_done++;
        }
      }
    }
    /* Keep the output aligned with the declared block size. */
    size_t written = (size_t)(b + 1) * spb * channels;
    out = dec->pcm + written;
  }
  return (uint32_t)total_frames;
}

static uint32_t decode_pcm(audio_decoder* dec, const uint8_t* data,
                           uint32_t size) {
  uint32_t channels = dec->channels;
  uint32_t bytes_per = (dec->bits_per_sample + 7u) / 8u;
  uint32_t frame_bytes = channels * bytes_per;
  if (frame_bytes == 0) return 0;
  uint32_t frames = size / frame_bytes;
  size_t total_samples = (size_t)frames * channels;
  if (total_samples > ((size_t)-1) / sizeof(int16_t)) return 0;
  if (!ensure_pcm(dec, total_samples * sizeof(int16_t))) return 0;
  int16_t* out = dec->pcm;
  for (uint32_t i = 0; i < total_samples; ++i) {
    switch (bytes_per) {
      case 1:
        *out++ = (int16_t)(((int)data[i] - 128) << 8);
        break;
      case 2:
        *out++ = (int16_t)rd16(data + 2u * i);
        break;
      case 3: {
        const uint8_t* p = data + 3u * i;
        int32_t v = (int32_t)(p[0] | ((uint32_t)p[1] << 8) |
                              ((uint32_t)p[2] << 16));
        if (v & 0x800000) v -= 0x1000000;
        *out++ = clamp16((int)(v >> 8));
        break;
      }
      default: {
        const uint8_t* p = data + 4u * i;
        int32_t v = (int32_t)rd16(p + 2);
        *out++ = clamp16((int)v);
        break;
      }
    }
  }
  return frames;
}

static int ima_expand(int* step_index, int nibble) {
  int step = ima_step_table[*step_index];
  int delta = nibble & 7;
  int diff = ((2 * delta + 1) * step) >> 3;
  *step_index += ima_index[nibble & 15];
  if (*step_index < 0) *step_index = 0;
  if (*step_index > 88) *step_index = 88;
  return (nibble & 8) ? -diff : diff;
}

static uint32_t decode_ima(audio_decoder* dec, const uint8_t* data,
                           uint32_t size) {
  uint32_t channels = dec->channels;
  uint32_t block_align = dec->block_align;
  uint32_t header = 4u * channels;
  if (block_align <= header) return 0;
  uint32_t blocks = size / block_align;
  if (blocks == 0) return 0;
  uint32_t spb = dec->samples_per_block;
  if (spb < 1) spb = 1;
  size_t total_frames = (size_t)blocks * spb;
  size_t total_samples = total_frames * channels;
  if (total_samples > ((size_t)-1) / sizeof(int16_t)) return 0;
  if (!ensure_pcm(dec, total_samples * sizeof(int16_t))) return 0;

  int16_t* out = dec->pcm;
  for (uint32_t b = 0; b < blocks; ++b) {
    const uint8_t* blk = data + (size_t)b * block_align;
    int sample[2] = {0, 0};
    int index[2] = {0, 0};
    for (uint32_t c = 0; c < channels; ++c) {
      sample[c] = (int16_t)rd16(blk + 4u * c);
      index[c] = blk[4u * c + 2];
      if (index[c] > 88) index[c] = 88;
      *out++ = (int16_t)sample[c];
    }
    uint32_t frames_done = 1;
    const uint8_t* p = blk + header;
    const uint8_t* end = blk + block_align;
    if (channels == 1) {
      while (p < end && frames_done < spb) {
        uint8_t v = *p++;
        for (int half = 0; half < 2 && frames_done < spb; ++half) {
          int nib = half ? (v >> 4) : (v & 15);
          sample[0] = clamp16(sample[0] + ima_expand(&index[0], nib));
          *out++ = (int16_t)sample[0];
          frames_done++;
        }
      }
    } else {
      while (p + 8 <= end && frames_done < spb) {
        int16_t frame_samples[8][2];
        for (uint32_t c = 0; c < 2; ++c) {
          for (int i = 0; i < 4; ++i) {
            uint8_t v = p[c * 4 + (uint32_t)i];
            for (int half = 0; half < 2; ++half) {
              int nib = half ? (v >> 4) : (v & 15);
              sample[c] = clamp16(sample[c] + ima_expand(&index[c], nib));
              frame_samples[i * 2 + half][c] = (int16_t)sample[c];
            }
          }
        }
        for (uint32_t i = 0; i < 8 && frames_done < spb; ++i) {
          *out++ = frame_samples[i][0];
          *out++ = frame_samples[i][1];
          frames_done++;
        }
        p += 8;
      }
    }
    out = dec->pcm + (size_t)(b + 1) * spb * channels;
  }
  return (uint32_t)total_frames;
}

uint32_t audio_decode(audio_decoder* dec, const uint8_t* data, uint32_t size,
                      const int16_t** pcm) {
  if (pcm) *pcm = NULL;
  if (!dec || !data || size == 0) return 0;
  uint32_t frames = 0;
  switch (dec->format_tag) {
    case 1:
      frames = decode_pcm(dec, data, size);
      break;
    case 2:
      frames = decode_ms(dec, data, size);
      break;
    case 0x11:
      frames = decode_ima(dec, data, size);
      break;
    default:
      break;
  }
  if (frames && pcm) *pcm = dec->pcm;
  return frames;
}
