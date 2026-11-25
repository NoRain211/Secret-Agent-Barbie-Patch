#include "avi_builder.h"

#include <stdlib.h>
#include <string.h>

#define FCC(a, b, c, d)                                                       \
  ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) |                   \
   ((uint32_t)(uint8_t)(c) << 16) | ((uint32_t)(uint8_t)(d) << 24))

typedef struct {
  uint8_t* data;
  size_t len, cap;
  bool failed;
} outbuf;

static void put(outbuf* b, const void* data, size_t n) {
  if (b->failed) return;
  if (b->len + n > b->cap) {
    size_t next = b->cap ? b->cap : 1024;
    while (next < b->len + n) next *= 2;
    uint8_t* grown = realloc(b->data, next);
    if (!grown) {
      b->failed = true;
      return;
    }
    b->data = grown;
    b->cap = next;
  }
  memcpy(b->data + b->len, data, n);
  b->len += n;
}

static void put_u8(outbuf* b, uint8_t v) { put(b, &v, 1); }

static void put_u16(outbuf* b, uint16_t v) {
  uint8_t p[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
  put(b, p, 2);
}

static void put_u32(outbuf* b, uint32_t v) {
  uint8_t p[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16),
                  (uint8_t)(v >> 24)};
  put(b, p, 4);
}

static void put_fourcc(outbuf* b, uint32_t v) { put_u32(b, v); }

static size_t begin_chunk(outbuf* b, uint32_t fourcc) {
  put_fourcc(b, fourcc);
  size_t at = b->len;
  put_u32(b, 0);
  return at;
}

static void end_chunk(outbuf* b, size_t at) {
  if (b->failed) return;
  uint32_t size = (uint32_t)(b->len - at - 4);
  memcpy(b->data + at, &size, 4);
  if (size & 1) put_u8(b, 0);
}

static size_t begin_list(outbuf* b, uint32_t type) {
  size_t at = begin_chunk(b, FCC('L', 'I', 'S', 'T'));
  put_fourcc(b, type);
  return at;
}

static bool list_add(avi_builder_list* list, const void* data, uint32_t size) {
  if (list->count == list->cap) {
    uint32_t next = list->cap ? list->cap * 2 : 8;
    uint8_t** d = realloc(list->data, (size_t)next * sizeof(*d));
    if (!d) return false;
    uint32_t* s = realloc(list->size, (size_t)next * sizeof(*s));
    if (!s) return false;
    list->data = d;
    list->size = s;
    list->cap = next;
  }
  uint8_t* copy = malloc(size ? size : 1);
  if (!copy) return false;
  if (size) memcpy(copy, data, size);
  list->data[list->count] = copy;
  list->size[list->count] = size;
  list->count++;
  return true;
}

void avi_builder_init(avi_builder* b, uint32_t width, uint32_t height,
                      uint32_t fps) {
  memset(b, 0, sizeof(*b));
  b->width = width;
  b->height = height;
  b->fps = fps ? fps : 15;
  b->compression = FCC('c', 'v', 'i', 'd');
  b->bit_count = 24;
}

void avi_builder_video_format(avi_builder* b, uint32_t compression,
                              uint16_t bit_count) {
  b->compression = compression;
  b->bit_count = bit_count;
}

void avi_builder_palette(avi_builder* b, const uint32_t* colors,
                         uint32_t count) {
  if (count > 256) count = 256;
  b->palette_count = count;
  for (uint32_t i = 0; i < count; ++i) b->palette[i] = colors[i];
}

void avi_builder_audio_pcm(avi_builder* b, uint16_t channels,
                           uint32_t sample_rate, uint16_t bits) {
  b->have_audio = true;
  b->audio_tag = 1;
  b->channels = channels;
  b->sample_rate = sample_rate;
  b->bits = bits;
  b->block_align = (uint16_t)(channels * ((bits + 7) / 8));
}

void avi_builder_audio_ms_adpcm(avi_builder* b, uint16_t channels,
                                uint32_t sample_rate, uint16_t block_align,
                                uint16_t samples_per_block) {
  b->have_audio = true;
  b->audio_tag = 2;
  b->channels = channels;
  b->sample_rate = sample_rate;
  b->bits = 4;
  b->block_align = block_align;
  b->samples_per_block = samples_per_block;
  b->num_coef = 7;
  static const int16_t defaults[7][2] = {
      {256, 0},  {512, -256}, {0, 0},   {192, 64},
      {240, 0},  {460, -208}, {392, -232}};
  memcpy(b->coef, defaults, sizeof(b->coef));
}

bool avi_builder_add_video(avi_builder* b, const void* data, uint32_t size) {
  return list_add(&b->video, data, size);
}

bool avi_builder_add_audio(avi_builder* b, const void* data, uint32_t size) {
  return list_add(&b->audio, data, size);
}

struct index_entry {
  uint32_t fourcc;
  uint32_t offset;
  uint32_t size;
};

uint8_t* avi_builder_finish(avi_builder* b, size_t* out_size) {
  outbuf out;
  memset(&out, 0, sizeof(out));
  size_t riff = begin_chunk(&out, FCC('R', 'I', 'F', 'F'));
  put_fourcc(&out, FCC('A', 'V', 'I', ' '));

  size_t hdrl = begin_list(&out, FCC('h', 'd', 'r', 'l'));
  {
    /* avih */
    size_t avih = begin_chunk(&out, FCC('a', 'v', 'i', 'h'));
    put_u32(&out, b->fps ? 1000000u / b->fps : 66666u);
    put_u32(&out, 0);
    put_u32(&out, 0);
    put_u32(&out, 0x10); /* AVIF_HASINDEX */
    put_u32(&out, b->video.count);
    put_u32(&out, 0);
    put_u32(&out, b->have_audio ? 2u : 1u);
    put_u32(&out, 0);
    put_u32(&out, b->width);
    put_u32(&out, b->height);
    for (int i = 0; i < 4; ++i) put_u32(&out, 0);
    end_chunk(&out, avih);

    /* video strl */
    size_t strl = begin_list(&out, FCC('s', 't', 'r', 'l'));
    size_t strh = begin_chunk(&out, FCC('s', 't', 'r', 'h'));
    put_fourcc(&out, FCC('v', 'i', 'd', 's'));
    put_fourcc(&out, b->compression);
    put_u32(&out, 0);
    put_u16(&out, 0);
    put_u16(&out, 0);
    put_u32(&out, 0);
    put_u32(&out, 1);
    put_u32(&out, b->fps);
    put_u32(&out, 0);
    put_u32(&out, b->video.count);
    put_u32(&out, 0);
    put_u32(&out, 0xFFFFFFFFu);
    put_u32(&out, 0);
    put_u16(&out, 0);
    put_u16(&out, 0);
    put_u16(&out, (uint16_t)b->width);
    put_u16(&out, (uint16_t)b->height);
    end_chunk(&out, strh);

    size_t strf = begin_chunk(&out, FCC('s', 't', 'r', 'f'));
    uint32_t stride = ((b->width * b->bit_count + 31u) / 32u) * 4u;
    put_u32(&out, 40);
    put_u32(&out, b->width);
    put_u32(&out, b->video_top_down ? (uint32_t)(-(int32_t)b->height)
                                    : b->height);
    put_u16(&out, 1);
    put_u16(&out, b->bit_count);
    put_fourcc(&out, b->compression);
    put_u32(&out, stride * b->height);
    put_u32(&out, 0);
    put_u32(&out, 0);
    put_u32(&out, b->palette_count);
    put_u32(&out, b->palette_count);
    for (uint32_t i = 0; i < b->palette_count; ++i) {
      uint32_t c = b->palette[i];
      put_u8(&out, (uint8_t)c);
      put_u8(&out, (uint8_t)(c >> 8));
      put_u8(&out, (uint8_t)(c >> 16));
      put_u8(&out, 0);
    }
    end_chunk(&out, strf);
    end_chunk(&out, strl);

    if (b->have_audio) {
      size_t astrl = begin_list(&out, FCC('s', 't', 'r', 'l'));
      size_t astrh = begin_chunk(&out, FCC('s', 't', 'r', 'h'));
      put_fourcc(&out, FCC('a', 'u', 'd', 's'));
      put_u32(&out, 0);
      put_u32(&out, 0);
      put_u16(&out, 0);
      put_u16(&out, 0);
      put_u32(&out, 0);
      put_u32(&out, b->block_align ? b->block_align : 1);
      put_u32(&out, b->sample_rate);
      put_u32(&out, 0);
      put_u32(&out, 0);
      put_u32(&out, 0);
      put_u32(&out, 0xFFFFFFFFu);
      put_u32(&out, b->block_align);
      for (int i = 0; i < 4; ++i) put_u16(&out, 0);
      end_chunk(&out, astrh);

      size_t astrf = begin_chunk(&out, FCC('s', 't', 'r', 'f'));
      put_u16(&out, b->audio_tag);
      put_u16(&out, b->channels);
      put_u32(&out, b->sample_rate);
      uint32_t avg = b->block_align && b->samples_per_block
                         ? (uint32_t)((uint64_t)b->sample_rate * b->block_align /
                                      b->samples_per_block)
                         : (uint32_t)b->sample_rate * b->channels * b->bits / 8;
      put_u32(&out, avg);
      put_u16(&out, b->block_align);
      put_u16(&out, b->bits);
      if (b->audio_tag == 2) {
        put_u16(&out, 32);
        put_u16(&out, b->samples_per_block);
        put_u16(&out, b->num_coef);
        for (uint32_t i = 0; i < b->num_coef && i < 7; ++i) {
          put_u16(&out, (uint16_t)b->coef[i][0]);
          put_u16(&out, (uint16_t)b->coef[i][1]);
        }
      } else {
        put_u16(&out, 0);
      }
      end_chunk(&out, astrf);
      end_chunk(&out, astrl);
    }
  }
  end_chunk(&out, hdrl);

  size_t movi = begin_list(&out, FCC('m', 'o', 'v', 'i'));
  size_t movi_fourcc = movi + 8;
  struct index_entry* index = NULL;
  uint32_t index_count = 0;
  if (b->video.count || b->audio.count) {
    index = calloc((size_t)b->video.count + b->audio.count, sizeof(*index));
    if (!index) out.failed = true;
  }
  for (uint32_t i = 0; i < b->video.count && index; ++i) {
    size_t header = out.len;
    size_t c = begin_chunk(&out, FCC('0', '0', 'd', 'c'));
    put(&out, b->video.data[i], b->video.size[i]);
    end_chunk(&out, c);
    index[index_count++] = (struct index_entry){
        FCC('0', '0', 'd', 'c'),
        (uint32_t)(header - movi_fourcc), b->video.size[i]};
  }
  for (uint32_t i = 0; i < b->audio.count && index; ++i) {
    size_t header = out.len;
    size_t c = begin_chunk(&out, FCC('0', '1', 'w', 'b'));
    put(&out, b->audio.data[i], b->audio.size[i]);
    end_chunk(&out, c);
    index[index_count++] = (struct index_entry){
        FCC('0', '1', 'w', 'b'),
        (uint32_t)(header - movi_fourcc), b->audio.size[i]};
  }
  end_chunk(&out, movi);

  if (index) {
    size_t idx = begin_chunk(&out, FCC('i', 'd', 'x', '1'));
    for (uint32_t i = 0; i < index_count; ++i) {
      put_fourcc(&out, index[i].fourcc);
      put_u32(&out, 0x10);
      put_u32(&out, index[i].offset);
      put_u32(&out, index[i].size);
    }
    end_chunk(&out, idx);
    free(index);
  }
  end_chunk(&out, riff);

  if (out.failed) {
    free(out.data);
    return NULL;
  }
  if (out_size) *out_size = out.len;
  return out.data;
}

void avi_builder_free(avi_builder* b) {
  for (uint32_t i = 0; i < b->video.count; ++i) free(b->video.data[i]);
  for (uint32_t i = 0; i < b->audio.count; ++i) free(b->audio.data[i]);
  free(b->video.data);
  free(b->video.size);
  free(b->audio.data);
  free(b->audio.size);
  memset(b, 0, sizeof(*b));
}
