#include "avi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FOURCC_(a, b, c, d)                                                  \
  ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) |                  \
   ((uint32_t)(uint8_t)(c) << 16) | ((uint32_t)(uint8_t)(d) << 24))

#define FCC_RIFF FOURCC_('R', 'I', 'F', 'F')
#define FCC_AVI_ FOURCC_('A', 'V', 'I', ' ')
#define FCC_LIST FOURCC_('L', 'I', 'S', 'T')
#define FCC_hdrl FOURCC_('h', 'd', 'r', 'l')
#define FCC_movi FOURCC_('m', 'o', 'v', 'i')
#define FCC_strl FOURCC_('s', 't', 'r', 'l')
#define FCC_rec_ FOURCC_('r', 'e', 'c', ' ')
#define FCC_avih FOURCC_('a', 'v', 'i', 'h')
#define FCC_strh FOURCC_('s', 't', 'r', 'h')
#define FCC_strf FOURCC_('s', 't', 'r', 'f')
#define FCC_idx1 FOURCC_('i', 'd', 'x', '1')
#define FCC_vids FOURCC_('v', 'i', 'd', 's')
#define FCC_auds FOURCC_('a', 'u', 'd', 's')
#define FCC_cvid FOURCC_('c', 'v', 'i', 'd')

#define MAX_FILE_SIZE (2u * 1024u * 1024u * 1024u)

static uint16_t rd16(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static int32_t rds32(const uint8_t* p) { return (int32_t)rd32(p); }

static uint32_t chunk_id(const uint8_t* p) { return rd32(p); }

static bool append_chunk(avi_chunk** list, uint32_t* count, uint32_t* cap,
                         uint32_t offset, uint32_t size,
                         uint64_t start_sample) {
  if (*count == *cap) {
    uint32_t next = *cap ? *cap * 2u : 64u;
    if (next < *cap) return false;
    avi_chunk* grown = realloc(*list, (size_t)next * sizeof(**list));
    if (!grown) return false;
    *list = grown;
    *cap = next;
  }
  (*list)[*count].offset = offset;
  (*list)[*count].size = size;
  (*list)[*count].start_sample = start_sample;
  (*count)++;
  return true;
}

static void parse_avih(avi_file* avi, const uint8_t* p, size_t size) {
  if (size < 40) return;
  avi->usec_per_frame = rd32(p + 0);
  if (avi->usec_per_frame == 0 && rd32(p + 16) != 0) {
    /* No per-frame time: derive it later from the stream rate. */
  }
}

static void parse_strh(avi_stream* stream, const uint8_t* p, size_t size) {
  if (size < 48) return;
  stream->present = true;
  stream->type = rd32(p + 0);
  stream->handler = rd32(p + 4);
  stream->scale = rd32(p + 20);
  stream->rate = rd32(p + 24);
  stream->length = rd32(p + 32);
  stream->sample_size = rd32(p + 44);
}

static void parse_video_strf(avi_stream* s, const uint8_t* p, size_t size) {
  if (size < 40) return;
  int32_t width = rds32(p + 4);
  int32_t height = rds32(p + 8);
  s->top_down = height < 0;
  if (height < 0) height = -height;
  s->width = (uint32_t)width;
  s->height = (uint32_t)height;
  s->bit_count = rd16(p + 14);
  s->compression = rd32(p + 16);
  s->image_size = rd32(p + 20);
  if (s->compression == 3 && size >= 52) {
    s->red_mask = rd32(p + 40);
    s->green_mask = rd32(p + 44);
    s->blue_mask = rd32(p + 48);
  }
  if (s->bit_count <= 8 && size >= 44) {
    s->palette_count = rd32(p + 32);
    if (s->palette_count == 0 || s->palette_count > 256)
      s->palette_count = 256;
    if (size < 40u + 4u * s->palette_count)
      s->palette_count = (uint32_t)((size - 40u) / 4u);
    for (uint32_t i = 0; i < s->palette_count; ++i) {
      const uint8_t* e = p + 40 + 4 * i;
      /* Stored as B, G, R, reserved. */
      s->palette[i] = ((uint32_t)e[2] << 16) | ((uint32_t)e[1] << 8) | e[0];
    }
  }
}

static void parse_audio_strf(avi_stream* s, const uint8_t* p, size_t size) {
  if (size < 16) return;
  s->format_tag = rd16(p + 0);
  s->channels = rd16(p + 2);
  s->sample_rate = rd32(p + 4);
  s->avg_bytes_per_sec = rd32(p + 8);
  s->block_align = rd16(p + 12);
  s->bits_per_sample = rd16(p + 14);
  if (size >= 18) {
    uint16_t cb = rd16(p + 16);
    (void)cb;
  }
  if (s->format_tag == 2 && size >= 22) {
    s->samples_per_block = rd16(p + 18);
    s->num_coef = rd16(p + 20);
    if (s->num_coef > 7) s->num_coef = 7;
    if (size >= 22u + 4u * s->num_coef) {
      for (uint16_t i = 0; i < s->num_coef; ++i) {
        s->coef[i][0] = (int16_t)rd16(p + 22 + 4 * i);
        s->coef[i][1] = (int16_t)rd16(p + 24 + 4 * i);
      }
    }
  } else if (s->format_tag == 0x11 && s->block_align > 4u * s->channels &&
             s->channels > 0) {
    /* IMA ADPCM: ((block_align - 4*channels) * 2 / channels) + 1 samples. */
    s->samples_per_block =
        (uint16_t)(((s->block_align - 4u * s->channels) * 2u) /
                       s->channels +
                   1u);
  }
}

static bool parse_strl(avi_file* avi, const uint8_t* p, size_t size,
                       uint32_t stream_index) {
  size_t off = 0;
  avi_stream stream;
  memset(&stream, 0, sizeof(stream));
  bool have_strh = false;
  while (off + 8 <= size) {
    uint32_t id = chunk_id(p + off);
    uint32_t csize = rd32(p + off + 4);
    size_t data = off + 8;
    if (csize > size - data) csize = (uint32_t)(size - data);
    if (id == FCC_strh) {
      parse_strh(&stream, p + data, csize);
      have_strh = true;
    } else if (id == FCC_strf) {
      if (stream.type == FCC_vids)
        parse_video_strf(&stream, p + data, csize);
      else if (stream.type == FCC_auds)
        parse_audio_strf(&stream, p + data, csize);
    }
    off = data + csize + (csize & 1u);
  }
  if (!have_strh) return true;
  if (stream.type == FCC_vids && avi->video_stream < 0) {
    avi->video_stream = (int32_t)stream_index;
    avi->video = stream;
  } else if (stream.type == FCC_auds && avi->audio_stream < 0) {
    avi->audio_stream = (int32_t)stream_index;
    avi->audio = stream;
  }
  return true;
}

static void parse_hdrl(avi_file* avi, const uint8_t* p, size_t size) {
  size_t off = 0;
  uint32_t stream_index = 0;
  while (off + 8 <= size) {
    uint32_t id = chunk_id(p + off);
    uint32_t csize = rd32(p + off + 4);
    size_t data = off + 8;
    if (csize > size - data) csize = (uint32_t)(size - data);
    if (id == FCC_avih) {
      parse_avih(avi, p + data, csize);
    } else if (id == FCC_LIST && csize >= 4) {
      uint32_t list_type = chunk_id(p + data);
      if (list_type == FCC_strl) {
        parse_strl(avi, p + data + 4, csize - 4, stream_index);
        stream_index++;
      }
    }
    off = data + csize + (csize & 1u);
  }
}

uint64_t avi_audio_samples(const avi_file* avi, uint64_t bytes) {
  const avi_stream* a = &avi->audio;
  if (!a->present) return 0;
  switch (a->format_tag) {
    case 1: { /* PCM */
      uint64_t frame_bytes =
          (uint64_t)a->channels * ((a->bits_per_sample + 7u) / 8u);
      return frame_bytes ? bytes / frame_bytes : 0;
    }
    case 2: { /* MS ADPCM */
      if (!a->block_align || !a->samples_per_block) return 0;
      return (bytes / a->block_align) * a->samples_per_block;
    }
    case 0x11: { /* IMA ADPCM */
      if (!a->block_align || !a->samples_per_block) return 0;
      return (bytes / a->block_align) * a->samples_per_block;
    }
    default:
      if (a->avg_bytes_per_sec && a->sample_rate)
        return (bytes * a->sample_rate) / a->avg_bytes_per_sec;
      return 0;
  }
}

static bool is_video_chunk(uint32_t id, uint32_t stream) {
  char idbuf[4];
  memcpy(idbuf, &id, 4);
  return idbuf[0] == (char)('0' + (stream / 10)) &&
         idbuf[1] == (char)('0' + (stream % 10)) &&
         (idbuf[2] == 'd') && (idbuf[3] == 'c' || idbuf[3] == 'b');
}

static bool is_audio_chunk(uint32_t id, uint32_t stream) {
  char idbuf[4];
  memcpy(idbuf, &id, 4);
  return idbuf[0] == (char)('0' + (stream / 10)) &&
         idbuf[1] == (char)('0' + (stream % 10)) && idbuf[2] == 'w' &&
         idbuf[3] == 'b';
}

static void scan_movi(avi_file* avi, const uint8_t* base, size_t file_size,
                      size_t off, size_t end, uint32_t* frame_cap,
                      uint32_t* audio_cap, uint64_t* audio_samples,
                      int depth) {
  if (depth > 8) return;
  while (off + 8 <= end && off + 8 <= file_size) {
    uint32_t id = chunk_id(base + off);
    uint32_t csize = rd32(base + off + 4);
    size_t data = off + 8;
    size_t next = data + csize + (csize & 1u);
    if (csize > end - data) {
      csize = (uint32_t)(end - data);
      next = data + csize;
    }
    if (id == FCC_LIST) {
      if (csize >= 4) {
        uint32_t list_type = chunk_id(base + data);
        if (list_type == FCC_movi || list_type == FCC_rec_)
          scan_movi(avi, base, file_size, data + 4, data + csize, frame_cap,
                    audio_cap, audio_samples, depth + 1);
      }
    } else if (avi->video_stream >= 0 &&
               is_video_chunk(id, avi->video_stream_index)) {
      /* Zero-size video chunks are dropped/duplicate frames: keep them so
       * the frame timeline matches the AVI header. */
      append_chunk(&avi->frames, &avi->frame_count, frame_cap,
                   (uint32_t)data, csize, 0);
    } else if (avi->audio_stream >= 0 &&
               is_audio_chunk(id, avi->audio_stream_index)) {
      if (csize > 0) {
        if (append_chunk(&avi->audio_chunks, &avi->audio_chunk_count,
                         audio_cap, (uint32_t)data, csize, *audio_samples))
          *audio_samples += avi_audio_samples(avi, csize);
      }
    }
    if (next <= off) break;
    off = next;
  }
}

/* Fallback: build the index from idx1 when movi scanning found no frames. */
static void scan_idx1(avi_file* avi, const uint8_t* base, size_t idx_off,
                      size_t idx_size, size_t movi_off, uint32_t* frame_cap,
                      uint32_t* audio_cap, uint64_t* audio_samples) {
  if (movi_off < 4) return;
  size_t count = idx_size / 16u;
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* e = base + idx_off + 16u * i;
    uint32_t id = rd32(e);
    uint32_t flags = rd32(e + 4);
    uint32_t rel = rd32(e + 8);
    uint32_t size = rd32(e + 12);
    (void)flags;
    /* idx1 offsets are usually relative to the 'movi' FourCC; some writers
     * use the first chunk instead.  Pick the base that validates. */
    size_t candidates[3] = {movi_off - 4u, movi_off, movi_off + 4u};
    size_t data = 0;
    bool found = false;
    for (int c = 0; c < 3; ++c) {
      size_t pos = candidates[c] + rel;
      if (pos + 8 > avi->size) continue;
      if (chunk_id(base + pos) == id &&
          rd32(base + pos + 4) >= size) {
        data = pos + 8;
        found = true;
        break;
      }
    }
    if (!found) continue;
    if ((size_t)data + size > avi->size) continue;
    if (avi->video_stream >= 0 &&
        is_video_chunk(id, avi->video_stream_index)) {
      append_chunk(&avi->frames, &avi->frame_count, frame_cap,
                   (uint32_t)data, size, 0);
    } else if (avi->audio_stream >= 0 &&
               is_audio_chunk(id, avi->audio_stream_index)) {
      if (size && append_chunk(&avi->audio_chunks, &avi->audio_chunk_count,
                               audio_cap, (uint32_t)data, size, *audio_samples))
        *audio_samples += avi_audio_samples(avi, size);
    }
  }
}

static void compute_timing(avi_file* avi) {
  double fps = 0.0;
  if (avi->video.rate && avi->video.scale)
    fps = (double)avi->video.rate / (double)avi->video.scale;
  if (fps <= 0.0 && avi->usec_per_frame)
    fps = 1e6 / (double)avi->usec_per_frame;
  if (fps <= 0.0) fps = 15.0;
  avi->duration = avi->frame_count / fps;
}

bool avi_video_supported(const avi_file* avi) {
  if (!avi || !avi->video.present) return false;
  switch (avi->video.compression) {
    case FCC_cvid:
    case 0: /* BI_RGB */
    case 3: /* BI_BITFIELDS */
      return true;
    default:
      return false;
  }
}

static bool parse_avi(avi_file* avi) {
  const uint8_t* p = avi->data;
  size_t size = avi->size;
  if (size < 12 || chunk_id(p) != FCC_RIFF || chunk_id(p + 8) != FCC_AVI_)
    return false;

  uint64_t riff_size = 8ull + rd32(p + 4);
  size_t riff_end = riff_size < size ? (size_t)riff_size : size;
  size_t hdrl_off = 0, hdrl_size = 0;
  size_t movi_off = 0, movi_size = 0;
  size_t idx_off = 0, idx_size = 0;

  size_t off = 12;
  while (off + 8 <= riff_end) {
    uint32_t id = chunk_id(p + off);
    uint32_t csize = rd32(p + off + 4);
    size_t data = off + 8;
    if (csize > riff_end - data) csize = (uint32_t)(riff_end - data);
    if (id == FCC_LIST && csize >= 4) {
      uint32_t type = chunk_id(p + data);
      if (type == FCC_hdrl && hdrl_size == 0) {
        hdrl_off = data + 4;
        hdrl_size = csize - 4;
      } else if (type == FCC_movi && movi_size == 0) {
        movi_off = data + 4;
        movi_size = csize - 4;
      }
    } else if (id == FCC_idx1) {
      idx_off = data;
      idx_size = csize;
    }
    off = data + csize + (csize & 1u);
  }

  if (!hdrl_size) return false;
  parse_hdrl(avi, p + hdrl_off, hdrl_size);
  if (avi->video_stream < 0 || avi->video.width == 0 ||
      avi->video.height == 0 || avi->video.width > 16384 ||
      avi->video.height > 16384)
    return false;

  avi->video_stream_index = (uint32_t)avi->video_stream;
  avi->audio_stream_index =
      avi->audio_stream >= 0 ? (uint32_t)avi->audio_stream : 0;

  uint32_t frame_cap = 0, audio_cap = 0;
  uint64_t audio_samples = 0;
  /* A validated idx1 gives exact frame boundaries including zero-size
   * duplicate frames.  Fall back to walking movi when it is absent/broken. */
  if (idx_size && movi_size)
    scan_idx1(avi, p, idx_off, idx_size, movi_off, &frame_cap, &audio_cap,
              &audio_samples);
  if (avi->frame_count == 0 && movi_size)
    scan_movi(avi, p, size, movi_off, movi_off + movi_size, &frame_cap,
              &audio_cap, &audio_samples, 0);
  if (avi->frame_count == 0) return false;

  compute_timing(avi);
  return true;
}

bool avi_open_memory(avi_file* avi, const uint8_t* data, size_t size) {
  if (!avi) return false;
  memset(avi, 0, sizeof(*avi));
  avi->video_stream = -1;
  avi->audio_stream = -1;
  if (!data || size < 12 || size > MAX_FILE_SIZE) return false;
  avi->data = (uint8_t*)(uintptr_t)data;
  avi->size = size;
  avi->owns_data = false;
  if (!parse_avi(avi)) {
    avi_close(avi);
    return false;
  }
  return true;
}

bool avi_open(avi_file* avi, const char* path) {
  if (!avi || !path) return false;
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return false;
  }
  long len = ftell(f);
  if (len <= 0 || (uint64_t)len > MAX_FILE_SIZE) {
    fclose(f);
    return false;
  }
  if (fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    return false;
  }
  uint8_t* data = malloc((size_t)len);
  if (!data) {
    fclose(f);
    return false;
  }
  size_t got = fread(data, 1, (size_t)len, f);
  fclose(f);
  if (got != (size_t)len) {
    free(data);
    return false;
  }
  memset(avi, 0, sizeof(*avi));
  avi->video_stream = -1;
  avi->audio_stream = -1;
  avi->data = data;
  avi->size = got;
  avi->owns_data = true;
  if (!parse_avi(avi)) {
    avi_close(avi);
    return false;
  }
  return true;
}

void avi_close(avi_file* avi) {
  if (!avi) return;
  free(avi->frames);
  free(avi->audio_chunks);
  if (avi->owns_data) free(avi->data);
  memset(avi, 0, sizeof(*avi));
  avi->video_stream = -1;
  avi->audio_stream = -1;
}

const uint8_t* avi_frame_data(const avi_file* avi, uint32_t index,
                              uint32_t* size) {
  if (!avi || index >= avi->frame_count) {
    if (size) *size = 0;
    return NULL;
  }
  if (size) *size = avi->frames[index].size;
  return avi->data + avi->frames[index].offset;
}

double avi_frame_time(const avi_file* avi, uint32_t index) {
  if (!avi || avi->frame_count == 0) return 0.0;
  if (avi->video.rate && avi->video.scale)
    return (double)index * (double)avi->video.scale / (double)avi->video.rate;
  if (avi->usec_per_frame)
    return (double)index * (double)avi->usec_per_frame / 1e6;
  return avi->duration * (double)index / (double)avi->frame_count;
}

uint32_t avi_frame_at_time(const avi_file* avi, double seconds) {
  if (!avi || avi->frame_count == 0 || seconds <= 0.0) return 0;
  double fps = 0.0;
  if (avi->video.rate && avi->video.scale)
    fps = (double)avi->video.rate / (double)avi->video.scale;
  else if (avi->usec_per_frame)
    fps = 1e6 / (double)avi->usec_per_frame;
  if (fps <= 0.0) return 0;
  double f = seconds * fps;
  if (f >= (double)avi->frame_count) return avi->frame_count - 1;
  return (uint32_t)f;
}

const uint8_t* avi_audio_data(const avi_file* avi, uint32_t index,
                              uint32_t* size) {
  if (!avi || index >= avi->audio_chunk_count) {
    if (size) *size = 0;
    return NULL;
  }
  if (size) *size = avi->audio_chunks[index].size;
  return avi->data + avi->audio_chunks[index].offset;
}

uint64_t avi_audio_start_sample(const avi_file* avi, uint32_t index) {
  if (!avi || index >= avi->audio_chunk_count) return 0;
  return avi->audio_chunks[index].start_sample;
}
