/* DirectShow multimedia streaming (AMMultiMediaStream) for the cutscenes.
 *
 * The game's ?AVgsMovie@@ class (Source/Video/gsMovies.cpp) does exactly this
 * at VA 0x4952f0:
 *
 *   CoCreateInstance(CLSID_AMMultiMediaStream, NULL, CLSCTX_INPROC_SERVER,
 *                    IID_IAMMultiMediaStream, &stream);
 *   stream->Initialize(STREAMTYPE_READ, 0, NULL);
 *   stream->AddMediaStream(g_ddraw7, &MSPID_PrimaryVideo, 0, NULL);
 *   stream->AddMediaStream(NULL, &MSPID_PrimaryAudio,
 *                          AMMSF_ADDDEFAULTRENDERER, NULL);
 *   stream->OpenFile(wide_path, 0);
 *   stream->GetMediaStream(&MSPID_PrimaryVideo, &video);
 *   video->AllocateSample(0, &sample);
 *   sample->QueryInterface(IID_IDirectDrawStreamSample, &dd_sample);
 *   dd_sample->GetSurface(&surface, NULL);
 *   surface->QueryInterface(IID_IDirectDrawSurface7, &movie_surface);
 *   stream->SetState(STREAMSTATE_RUN);
 *   sample->Update(0, NULL, NULL, 0);           // first frame
 *   loop {
 *     Blt(movie_surface, ...);
 *     ... input ...
 *     hr = sample->Update(0, NULL, NULL, 0);    // blocks until next frame
 *   } while (hr == S_OK);
 *   stream->SetState(STREAMSTATE_STOP);
 *   if (hr != MS_S_ENDOFSTREAM) error_path();
 *
 * Only the interfaces and methods in that sequence are implemented fully.
 * Everything else returns a DirectShow-correct failure after logging through
 * sab_unimplemented().
 *
 * Guest objects contain no host pointers: each object's extra bytes hold a
 * slot index into the static tables below.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio.h"
#include "avi.h"
#include "cinepak.h"
#include "frame_decode.h"
#include "paths.h"
#include "sab/guest.h"
#include "sab/gfx.h"

/* ── HRESULTs (mmstream.h) ─────────────────────────────────────────────── */
#define S_OK 0x00000000u
#define S_FALSE 0x00000001u
#define E_NOTIMPL 0x80004001u
#define E_NOINTERFACE 0x80004002u
#define E_POINTER 0x80004003u
#define E_FAIL 0x80004005u
#define E_INVALIDARG 0x80070057u
#define E_OUTOFMEMORY 0x8007000Eu
#define MS_S_PENDING 0x00040001u
#define MS_S_NOUPDATE 0x00040002u
#define MS_S_ENDOFSTREAM 0x00040003u
#define MS_E_SAMPLEALLOC 0x80040401u
#define MS_E_PURPOSEID 0x80040402u
#define MS_E_NOSTREAM 0x80040403u
#define MS_E_NOSEEKING 0x80040404u
#define MS_E_INCOMPATIBLE 0x80040405u
#define MS_E_BUSY 0x80040406u
#define MS_E_NOTINIT 0x80040407u
#define MS_E_SOURCEALREADYDEFINED 0x80040408u
#define MS_E_INVALIDSTREAMTYPE 0x80040409u
#define MS_E_NOTRUNNING 0x8004040Au
#define HRESULT_FROM_WIN32_FILE_NOT_FOUND 0x80070002u

/* ── GUIDs and stream purposes ─────────────────────────────────────────── */
struct am_guid {
  uint8_t b[16];
};

static const struct am_guid IID_IUnknown = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00,
     0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const struct am_guid IID_IMultiMediaStream = {
    {0xBC, 0xD1, 0x02, 0xB5, 0x57, 0x9A, 0xD0, 0x11, 0x8F, 0xDE,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid IID_IAMMultiMediaStream = {
    {0x5C, 0x59, 0xBE, 0xBE, 0x6F, 0x9A, 0xD0, 0x11, 0x8F, 0xDE,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid IID_IMediaStream = {
    {0xBD, 0xD1, 0x02, 0xB5, 0x57, 0x9A, 0xD0, 0x11, 0x8F, 0xDE,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid IID_IDirectDrawMediaStream = {
    {0xCE, 0x4F, 0x10, 0xF4, 0x70, 0x9A, 0xD0, 0x11, 0x8F, 0xDE,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid IID_IStreamSample = {
    {0xBE, 0xD1, 0x02, 0xB5, 0x57, 0x9A, 0xD0, 0x11, 0x8F, 0xDE,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid IID_IDirectDrawStreamSample = {
    {0xCF, 0x4F, 0x10, 0xF4, 0x70, 0x9A, 0xD0, 0x11, 0x8F, 0xDE,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid IID_IAudioMediaStream = {
    {0x60, 0x75, 0x53, 0xF7, 0xBE, 0xA3, 0xD0, 0x11, 0x82, 0x12,
     0x00, 0xC0, 0x4F, 0xC3, 0x2C, 0x45}};
static const struct am_guid MSPID_PrimaryVideo = {
    {0x6A, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11, 0x8F, 0xDF,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};
static const struct am_guid MSPID_PrimaryAudio = {
    {0x6B, 0xF5, 0x5F, 0xA3, 0xDA, 0x9F, 0xD0, 0x11, 0x8F, 0xDF,
     0x00, 0xC0, 0x4F, 0xD9, 0x18, 0x9D}};

static bool guid_equals(uint32_t va, const struct am_guid* g) {
  if (!va) return false;
  return memcmp(SAB_G2H(va), g->b, 16) == 0;
}

/* ── Enums and flags ───────────────────────────────────────────────────── */
#define STREAMTYPE_READ 0
#define STREAMTYPE_WRITE 1
#define STREAMTYPE_TRANSFORM 2
#define STREAMSTATE_STOP 0
#define STREAMSTATE_RUN 1

#define MMSSF_HASCLOCK 0x1u
#define MMSSF_SUPPORTSEEK 0x2u

#define SSUPDATE_ASYNC 0x1u
#define SSUPDATE_CONTINUOUS 0x2u

#define AMMSF_ADDDEFAULTRENDERER 0x1u

/* ── Guest structures ──────────────────────────────────────────────────── */
struct am_ddpixelformat {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwFourCC;
  uint32_t dwRGBBitCount;
  uint32_t dwRBitMask;
  uint32_t dwGBitMask;
  uint32_t dwBBitMask;
  uint32_t dwRGBAlphaBitMask;
};

struct am_ddck {
  uint32_t dwColorSpaceLowValue;
  uint32_t dwColorSpaceHighValue;
};

struct am_ddcaps2 {
  uint32_t dwCaps;
  uint32_t dwCaps2;
  uint32_t dwCaps3;
  uint32_t dwCaps4;
};

/* DDSURFACEDESC (DX1..3), the argument type of GetFormat/SetFormat. */
struct am_ddsd {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwHeight;
  uint32_t dwWidth;
  uint32_t dwPitch;
  uint32_t dwBackBufferCount;
  uint32_t dwMipMapCount;
  uint32_t dwAlphaBitDepth;
  uint32_t dwReserved;
  uint32_t lpSurface;
  struct am_ddck ddck[4];
  struct am_ddpixelformat ddpf;
  uint32_t ddsCaps;
};

/* DDSURFACEDESC2, the argument type of IDirectDraw7::CreateSurface. */
struct am_ddsd2 {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwHeight;
  uint32_t dwWidth;
  uint32_t dwPitch;
  uint32_t dwBackBufferCount;
  uint32_t dwMipMapCount;
  uint32_t dwAlphaBitDepth;
  uint32_t dwReserved;
  uint32_t lpSurface;
  struct am_ddck ddck[4];
  struct am_ddpixelformat ddpf;
  struct am_ddcaps2 ddsCaps;
  uint32_t dwTextureStage;
};

_Static_assert(sizeof(struct am_ddpixelformat) == 32, "DDPIXELFORMAT");
_Static_assert(sizeof(struct am_ddsd) == 108, "DDSURFACEDESC");
_Static_assert(sizeof(struct am_ddsd2) == 124, "DDSURFACEDESC2");

#define DDSD_CAPS 0x00000001u
#define DDSD_HEIGHT 0x00000002u
#define DDSD_WIDTH 0x00000004u
#define DDSD_PITCH 0x00000008u
#define DDSD_PIXELFORMAT 0x00001000u
#define DDPF_ALPHAPIXELS 0x00000001u
#define DDPF_RGB 0x00000040u
#define DDPF_PALETTEINDEXED8 0x00000020u
#define DDSCAPS_OFFSCREENPLAIN 0x00000040u
#define DDSCAPS_SYSTEMMEMORY 0x00000800u

/* ── Host state ────────────────────────────────────────────────────────── */
#define AM_MAX_STREAMS 128
#define AM_MAX_SAMPLES 256

struct am_sample {
  bool used;
  uint32_t stream; /* stream slot */
  uint32_t surface_va;
  bool have_rect;
  int32_t rect[4];
  uint64_t start_100ns, end_100ns, current_100ns;
};

struct am_stream {
  bool used;
  uint32_t refs;
  uint32_t self_va;
  uint32_t video_va;
  uint32_t audio_va;
  uint32_t ddraw_va;
  bool initialized;
  bool video_added;
  bool audio_added;
  bool audio_renderer;
  int state; /* STREAMSTATE_* */

  avi_file avi;
  bool avi_open;
  cinepak_decoder* cinepak;
  uint8_t* rgba;
  uint32_t width, height, frame_count;
  double period; /* seconds */
  uint32_t frame;
  uint32_t decoded_frame;
  bool have_frame;
  bool eos;

  uint64_t clock_base_ns;
  uint64_t run_start_ns;

  bool have_fmt;
  uint32_t fmt_width, fmt_height;
  enum sab_pixel_format fmt;

  audio_decoder* audio;
  SDL_AudioStream* audio_stream;
  uint32_t audio_chunk;
};

static struct am_stream g_streams[AM_MAX_STREAMS];
static struct am_sample g_samples[AM_MAX_SAMPLES];

static uint64_t am_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static struct am_stream* stream_from_self(uint32_t self) {
  if (self < 8) return NULL;
  uint32_t slot = sab_rd32(self + 8);
  if (slot >= AM_MAX_STREAMS) return NULL;
  struct am_stream* s = &g_streams[slot];
  return s->used ? s : NULL;
}

static struct am_sample* sample_from_self(uint32_t self) {
  if (self < 8) return NULL;
  uint32_t slot = sab_rd32(self + 8);
  if (slot >= AM_MAX_SAMPLES) return NULL;
  struct am_sample* sam = &g_samples[slot];
  return sam->used ? sam : NULL;
}

/* ── COM object plumbing ───────────────────────────────────────────────── */
static uint32_t make_vtable(const struct sab_com_method* methods, size_t count,
                            uint32_t* cache) {
  if (*cache) return *cache;
  uint32_t vt = sab_guest_alloc((uint32_t)(4 * count), 4);
  if (!vt) return 0;
  for (size_t i = 0; i < count; ++i) {
    uint32_t fn = sab_register_host_fn(methods[i].name, methods[i].fn,
                                       methods[i].arg_bytes);
    if (!fn) return 0;
    sab_wr32(vt + 4 * (uint32_t)i, fn);
  }
  *cache = vt;
  return vt;
}

static uint32_t object_new(uint32_t vtable, uint32_t slot) {
  if (!vtable) return 0;
  uint32_t obj = sab_guest_alloc(4 + 8, 8);
  if (!obj) return 0;
  sab_wr32(obj, vtable);
  sab_wr32(obj + 4, 1); /* reference count */
  sab_wr32(obj + 8, slot);
  return obj;
}

/* Calls AddRef/Release on an interface owned by another module (or by us). */
static uint32_t iface_addref(uint32_t obj) {
  if (!obj) return 0;
  uint32_t vt = sab_rd32(obj);
  if (!vt) return 0;
  uint32_t fn = sab_rd32(vt + 4);
  if (!fn) return 0;
  return sab_call_guest(fn, 1, &obj);
}

static uint32_t iface_release(uint32_t obj) {
  if (!obj) return 0;
  uint32_t vt = sab_rd32(obj);
  if (!vt) return 0;
  uint32_t fn = sab_rd32(vt + 8);
  if (!fn) return 0;
  return sab_call_guest(fn, 1, &obj);
}

static uint32_t guest_refs(uint32_t obj) { return sab_rd32(obj + 4); }

static uint32_t common_addref(uint32_t obj) {
  uint32_t refs = guest_refs(obj) + 1;
  sab_wr32(obj + 4, refs);
  return refs;
}

static uint32_t common_release(uint32_t obj, void (*destroy)(uint32_t slot)) {
  uint32_t refs = guest_refs(obj);
  if (refs > 1) {
    refs--;
    sab_wr32(obj + 4, refs);
    return refs;
  }
  sab_wr32(obj + 4, 0);
  if (destroy) destroy(sab_rd32(obj + 8));
  return 0;
}

/* Weak fallback so the module's unit tests can provide their own surfaces
 * (the real implementation comes from runtime/ddraw). */
__attribute__((weak)) struct sab_surface* sab_surface_from_guest(uint32_t va) {
  (void)va;
  return NULL;
}
__attribute__((weak)) void sab_pump_events(void) {}

/* ── Format helpers ────────────────────────────────────────────────────── */
static void format_to_ddpf(enum sab_pixel_format fmt,
                           struct am_ddpixelformat* ddpf) {
  memset(ddpf, 0, sizeof(*ddpf));
  ddpf->dwSize = sizeof(*ddpf);
  switch (fmt) {
    case SAB_FMT_RGB565:
      ddpf->dwFlags = DDPF_RGB;
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0xF800;
      ddpf->dwGBitMask = 0x07E0;
      ddpf->dwBBitMask = 0x001F;
      break;
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
      ddpf->dwFlags = DDPF_RGB |
                      (fmt == SAB_FMT_ARGB1555 ? DDPF_ALPHAPIXELS : 0);
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0x7C00;
      ddpf->dwGBitMask = 0x03E0;
      ddpf->dwBBitMask = 0x001F;
      if (fmt == SAB_FMT_ARGB1555) ddpf->dwRGBAlphaBitMask = 0x8000;
      break;
    case SAB_FMT_ARGB4444:
      ddpf->dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
      ddpf->dwRGBBitCount = 16;
      ddpf->dwRBitMask = 0x0F00;
      ddpf->dwGBitMask = 0x00F0;
      ddpf->dwBBitMask = 0x000F;
      ddpf->dwRGBAlphaBitMask = 0xF000;
      break;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
      ddpf->dwFlags = DDPF_RGB |
                      (fmt == SAB_FMT_ARGB8888 ? DDPF_ALPHAPIXELS : 0);
      ddpf->dwRGBBitCount = 32;
      ddpf->dwRBitMask = 0x00FF0000;
      ddpf->dwGBitMask = 0x0000FF00;
      ddpf->dwBBitMask = 0x000000FF;
      if (fmt == SAB_FMT_ARGB8888) ddpf->dwRGBAlphaBitMask = 0xFF000000;
      break;
    case SAB_FMT_PAL8:
      ddpf->dwFlags = DDPF_PALETTEINDEXED8;
      ddpf->dwRGBBitCount = 8;
      break;
    default:
      format_to_ddpf(SAB_FMT_RGB565, ddpf);
      return;
  }
}

static enum sab_pixel_format ddpf_to_format(const struct am_ddpixelformat* d) {
  if (d->dwFlags & DDPF_PALETTEINDEXED8) return SAB_FMT_PAL8;
  if (d->dwRGBBitCount == 16) {
    if (d->dwRBitMask == 0xF800 && d->dwGBitMask == 0x07E0 &&
        d->dwBBitMask == 0x001F)
      return d->dwRGBAlphaBitMask ? SAB_FMT_ARGB1555 : SAB_FMT_RGB565;
    if (d->dwRBitMask == 0x7C00 && d->dwGBitMask == 0x03E0 &&
        d->dwBBitMask == 0x001F)
      return d->dwRGBAlphaBitMask ? SAB_FMT_ARGB1555 : SAB_FMT_XRGB1555;
    if (d->dwRBitMask == 0x0F00 && d->dwGBitMask == 0x00F0 &&
        d->dwBBitMask == 0x000F)
      return SAB_FMT_ARGB4444;
  }
  if (d->dwRGBBitCount == 32) {
    if (d->dwRBitMask == 0x00FF0000 && d->dwGBitMask == 0x0000FF00 &&
        d->dwBBitMask == 0x000000FF)
      return d->dwRGBAlphaBitMask ? SAB_FMT_ARGB8888 : SAB_FMT_XRGB8888;
  }
  return SAB_FMT_UNKNOWN;
}

static uint32_t rgba_pixel(enum sab_pixel_format fmt, uint8_t r, uint8_t g,
                           uint8_t b) {
  switch (fmt) {
    case SAB_FMT_RGB565:
      return ((uint32_t)(r >> 3) << 11) | ((uint32_t)(g >> 2) << 5) |
             (uint32_t)(b >> 3);
    case SAB_FMT_XRGB1555:
      return ((uint32_t)(r >> 3) << 10) | ((uint32_t)(g >> 3) << 5) |
             (uint32_t)(b >> 3);
    case SAB_FMT_ARGB1555:
      return 0x8000u | ((uint32_t)(r >> 3) << 10) |
             ((uint32_t)(g >> 3) << 5) | (uint32_t)(b >> 3);
    case SAB_FMT_ARGB4444:
      return 0xF000u | ((uint32_t)(r >> 4) << 8) | ((uint32_t)(g >> 4) << 4) |
             (uint32_t)(b >> 4);
    case SAB_FMT_XRGB8888:
      return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    case SAB_FMT_ARGB8888:
      return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
             (uint32_t)b;
    case SAB_FMT_PAL8:
      /* Nearest of the 3:3:2 system palette; the AVI's own palette is not
       * attached to the stream surface. */
      return ((uint32_t)(r >> 5) << 5) | ((uint32_t)(g >> 5) << 2) |
             (uint32_t)(b >> 6);
    default:
      return 0;
  }
}

/* Writes an RGBA8888 top-down frame into `surf`, scaled to `rect` (or the
 * whole surface when rect is NULL/empty). */
static void blit_rgba(struct sab_surface* surf, const uint8_t* rgba,
                      uint32_t src_w, uint32_t src_h, const int32_t* rect) {
  if (!surf || !surf->pixels || !rgba || src_w == 0 || src_h == 0) return;
  if (surf->format == SAB_FMT_Z16 || surf->format == SAB_FMT_Z24S8 ||
      surf->format == SAB_FMT_Z32 || surf->format == SAB_FMT_UNKNOWN)
    return;
  uint32_t bytes = 1;
  if (surf->format != SAB_FMT_PAL8) bytes = (surf->format == SAB_FMT_RGB565 ||
                                             surf->format == SAB_FMT_XRGB1555 ||
                                             surf->format == SAB_FMT_ARGB1555 ||
                                             surf->format == SAB_FMT_ARGB4444)
                                                ? 2
                                                : 4;
  int32_t left = 0, top = 0, right = (int32_t)surf->width;
  int32_t bottom = (int32_t)surf->height;
  if (rect && rect[2] > rect[0] && rect[3] > rect[1]) {
    left = rect[0];
    top = rect[1];
    right = rect[2];
    bottom = rect[3];
  }
  if (left < 0) left = 0;
  if (top < 0) top = 0;
  if (right > (int32_t)surf->width) right = (int32_t)surf->width;
  if (bottom > (int32_t)surf->height) bottom = (int32_t)surf->height;
  int32_t dw = right - left, dh = bottom - top;
  if (dw <= 0 || dh <= 0) return;
  for (int32_t y = 0; y < dh; ++y) {
    uint32_t sy = (uint32_t)((uint64_t)y * src_h / (uint32_t)dh);
    if (sy >= src_h) sy = src_h - 1;
    uint8_t* row = surf->pixels + (size_t)(top + y) * surf->pitch;
    for (int32_t x = 0; x < dw; ++x) {
      uint32_t sx = (uint32_t)((uint64_t)x * src_w / (uint32_t)dw);
      if (sx >= src_w) sx = src_w - 1;
      const uint8_t* p = rgba + ((size_t)sy * src_w + sx) * 4;
      uint32_t px = rgba_pixel(surf->format, p[0], p[1], p[2]);
      uint8_t* dst = row + (size_t)(left + x) * bytes;
      if (bytes == 1) {
        *dst = (uint8_t)px;
      } else if (bytes == 2) {
        uint16_t v = (uint16_t)px;
        memcpy(dst, &v, 2);
      } else {
        memcpy(dst, &px, 4);
      }
    }
  }
  surf->sync = SAB_SYNC_CPU_NEWER;
}

/* ── Media lifetime ────────────────────────────────────────────────────── */
static void close_audio(struct am_stream* s) {
  if (s->audio_stream) {
    SDL_DestroyAudioStream(s->audio_stream);
    s->audio_stream = NULL;
  }
  audio_destroy(s->audio);
  s->audio = NULL;
  s->audio_chunk = 0;
}

static void close_media(struct am_stream* s) {
  close_audio(s);
  if (s->cinepak) {
    cinepak_destroy(s->cinepak);
    s->cinepak = NULL;
    s->rgba = NULL;
  } else {
    free(s->rgba);
    s->rgba = NULL;
  }
  if (s->avi_open) avi_close(&s->avi);
  s->avi_open = false;
  s->width = s->height = s->frame_count = 0;
  s->period = 0.0;
  s->frame = 0;
  s->decoded_frame = UINT32_MAX;
  s->have_frame = false;
  s->eos = false;
  s->clock_base_ns = 0;
  s->run_start_ns = 0;
}

static uint32_t ensure_frame(struct am_stream* s, uint32_t target) {
  if (!s->avi_open || s->frame_count == 0) return 0;
  if (target >= s->frame_count) target = s->frame_count - 1;
  if (s->decoded_frame != UINT32_MAX && s->decoded_frame == target)
    return 1;
  if (s->decoded_frame == UINT32_MAX || target < s->decoded_frame) {
    if (s->cinepak) cinepak_reset(s->cinepak);
    s->decoded_frame = UINT32_MAX;
    s->have_frame = false;
    for (uint32_t f = 0; f <= target; ++f) {
      uint32_t size = 0;
      const uint8_t* data = avi_frame_data(&s->avi, f, &size);
      if (!data || size == 0) continue;
      if (video_decode_frame(&s->avi, s->cinepak, s->rgba, data, size)) {
        s->have_frame = true;
        s->decoded_frame = f;
      }
    }
  } else {
    for (uint32_t f = s->decoded_frame + 1; f <= target; ++f) {
      uint32_t size = 0;
      const uint8_t* data = avi_frame_data(&s->avi, f, &size);
      if (!data || size == 0) continue;
      if (video_decode_frame(&s->avi, s->cinepak, s->rgba, data, size)) {
        s->have_frame = true;
        s->decoded_frame = f;
      }
    }
  }
  return s->have_frame && s->decoded_frame == target;
}

static void feed_audio(struct am_stream* s, double t) {
  if (!s->audio_stream || !s->audio) return;
  uint32_t channels = audio_channels(s->audio);
  uint32_t rate = audio_rate(s->audio);
  if (!channels || !rate) return;
  while (s->audio_chunk < s->avi.audio_chunk_count) {
    uint32_t size = 0;
    const uint8_t* data = avi_audio_data(&s->avi, s->audio_chunk, &size);
    double start =
        (double)avi_audio_start_sample(&s->avi, s->audio_chunk) / (double)rate;
    if (start > t + 0.15) break;
    if (data && size) {
      const int16_t* pcm = NULL;
      uint32_t frames = audio_decode(s->audio, data, size, &pcm);
      if (frames && pcm)
        SDL_PutAudioStreamData(s->audio_stream, pcm,
                               (int)((size_t)frames * channels *
                                     sizeof(int16_t)));
    }
    s->audio_chunk++;
  }
}

static void open_audio(struct am_stream* s) {
  close_audio(s);
  if (!s->audio_renderer || !s->avi.audio.present) return;
  if (!audio_supported(&s->avi.audio)) {
    sab_log("amstream: unsupported AVI audio format %u",
            s->avi.audio.format_tag);
    return;
  }
  s->audio = audio_create(&s->avi.audio);
  if (!s->audio) return;
  if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      audio_destroy(s->audio);
      s->audio = NULL;
      return;
    }
  }
  SDL_AudioSpec spec;
  SDL_zero(spec);
  spec.format = SDL_AUDIO_S16;
  spec.channels = (int)audio_channels(s->audio);
  spec.freq = (int)audio_rate(s->audio);
  s->audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                              &spec, NULL, NULL);
  if (!s->audio_stream) {
    sab_log("amstream: SDL audio stream failed: %s", SDL_GetError());
    audio_destroy(s->audio);
    s->audio = NULL;
  }
}

static uint32_t open_media(struct am_stream* s, const char* path) {
  close_media(s);
  /* The game's movie class never Releases its previous graph: it overwrites
   * the interface pointers.  Free the decoded media of earlier stopped
   * streams so a long session does not hold every cutscene in memory.  The
   * guest objects stay valid (and harmless) until shutdown. */
  for (uint32_t i = 0; i < AM_MAX_STREAMS; ++i) {
    struct am_stream* other = &g_streams[i];
    if (other != s && other->used && other->state == STREAMSTATE_STOP &&
        other->avi_open)
      close_media(other);
  }
  if (!avi_open(&s->avi, path)) return HRESULT_FROM_WIN32_FILE_NOT_FOUND;
  s->avi_open = true;
  if (!avi_video_supported(&s->avi)) {
    sab_log("amstream: unsupported video codec %08x in %s",
            s->avi.video.compression, path);
    close_media(s);
    return E_FAIL;
  }
  s->width = s->avi.video.width;
  s->height = s->avi.video.height;
  s->frame_count = s->avi.frame_count;
  if (s->avi.video.rate && s->avi.video.scale)
    s->period = (double)s->avi.video.scale / (double)s->avi.video.rate;
  else if (s->avi.usec_per_frame)
    s->period = (double)s->avi.usec_per_frame / 1e6;
  else
    s->period = 1.0 / 15.0;
  if (s->period <= 0.0) s->period = 1.0 / 15.0;
  s->frame = 0;
  s->decoded_frame = UINT32_MAX;
  s->have_frame = false;
  s->eos = false;
  s->clock_base_ns = 0;
  s->run_start_ns = am_now_ns();
  if (s->avi.video.compression ==
      ('c' | ('v' << 8) | ('i' << 16) | ((uint32_t)'d' << 24))) {
    s->cinepak = cinepak_create(s->width, s->height);
    if (!s->cinepak) {
      close_media(s);
      return E_OUTOFMEMORY;
    }
    s->rgba = cinepak_rgba(s->cinepak);
  } else {
    s->rgba = malloc((size_t)s->width * s->height * 4);
    if (!s->rgba) {
      close_media(s);
      return E_OUTOFMEMORY;
    }
    memset(s->rgba, 0, (size_t)s->width * s->height * 4);
    for (size_t i = 0; i < (size_t)s->width * s->height; ++i)
      s->rgba[i * 4 + 3] = 255;
  }
  open_audio(s);
  return S_OK;
}

/* ── Clock ─────────────────────────────────────────────────────────────── */
static uint64_t stream_time_ns(struct am_stream* s) {
  uint64_t t = s->clock_base_ns;
  if (s->state == STREAMSTATE_RUN) t += am_now_ns() - s->run_start_ns;
  return t;
}

static uint64_t stream_duration_100ns(const struct am_stream* s) {
  return (uint64_t)((double)s->frame_count * s->period * 1e7);
}

/* ── IAMMultiMediaStream ───────────────────────────────────────────────── */
static void am_QueryInterface(void) {
  uint32_t self = ARG(0), riid = ARG(1), out = ARG(2);
  if (!out || !riid) {
    g_eax = E_POINTER;
    return;
  }
  if (guid_equals(riid, &IID_IUnknown) ||
      guid_equals(riid, &IID_IMultiMediaStream) ||
      guid_equals(riid, &IID_IAMMultiMediaStream)) {
    common_addref(self);
    sab_wr32(out, self);
    g_eax = S_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = E_NOINTERFACE;
}

static void am_AddRef(void) { g_eax = common_addref(ARG(0)); }

static void destroy_stream_slot(uint32_t slot) {
  if (slot >= AM_MAX_STREAMS) return;
  struct am_stream* s = &g_streams[slot];
  if (!s->used) return;
  close_media(s);
  memset(s, 0, sizeof(*s));
}

static void am_Release(void) { g_eax = common_release(ARG(0), destroy_stream_slot); }

static void am_GetInformation(void) {
  uint32_t flags = ARG(1), type = ARG(2);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (!flags || !type) {
    g_eax = E_POINTER;
    return;
  }
  sab_wr32(flags, MMSSF_HASCLOCK | MMSSF_SUPPORTSEEK);
  sab_wr32(type, STREAMTYPE_READ);
  g_eax = S_OK;
}

static void am_GetMediaStream(void) {
  uint32_t self = ARG(0), purpose = ARG(1), out = ARG(2);
  struct am_stream* s = stream_from_self(self);
  if (!s || !out || !purpose) {
    g_eax = E_POINTER;
    return;
  }
  uint32_t stream_va = 0;
  if (guid_equals(purpose, &MSPID_PrimaryVideo) && s->video_added)
    stream_va = s->video_va;
  else if (guid_equals(purpose, &MSPID_PrimaryAudio) && s->audio_added)
    stream_va = s->audio_va;
  if (!stream_va) {
    sab_wr32(out, 0);
    g_eax = MS_E_NOSTREAM;
    return;
  }
  iface_addref(stream_va);
  sab_wr32(out, stream_va);
  g_eax = S_OK;
}

static void am_EnumMediaStreams(void) {
  uint32_t self = ARG(0);
  int32_t index = (int32_t)ARG(1);
  uint32_t out = ARG(2);
  struct am_stream* s = stream_from_self(self);
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  uint32_t va = 0;
  if (index == 0 && s->video_added)
    va = s->video_va;
  else if (index == (s->video_added ? 1 : 0) && s->audio_added)
    va = s->audio_va;
  if (!va) {
    sab_wr32(out, 0);
    g_eax = S_FALSE;
    return;
  }
  iface_addref(va);
  sab_wr32(out, va);
  g_eax = S_OK;
}

static void am_GetState(void) {
  uint32_t out = ARG(1);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  sab_wr32(out, (uint32_t)s->state);
  g_eax = S_OK;
}

static void am_SetState(void) {
  uint32_t self = ARG(0);
  uint32_t state = ARG(1);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (state != STREAMSTATE_STOP && state != STREAMSTATE_RUN) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (state == STREAMSTATE_RUN && s->state != STREAMSTATE_RUN) {
    s->run_start_ns = am_now_ns();
    s->state = STREAMSTATE_RUN;
    if (s->audio_stream) {
      SDL_ResumeAudioStreamDevice(s->audio_stream);
      feed_audio(s, (double)stream_time_ns(s) / 1e9);
    }
  } else if (state == STREAMSTATE_STOP && s->state == STREAMSTATE_RUN) {
    s->clock_base_ns += am_now_ns() - s->run_start_ns;
    uint64_t dur = stream_duration_100ns(s) * 100u;
    if (s->clock_base_ns > dur) s->clock_base_ns = dur;
    s->state = STREAMSTATE_STOP;
    if (s->audio_stream) SDL_PauseAudioStreamDevice(s->audio_stream);
  } else {
    s->state = (int)state;
  }
  g_eax = S_OK;
}

static void am_GetTime(void) {
  uint32_t out = ARG(1);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  uint64_t t = stream_time_ns(s) / 100u;
  sab_wr32(out, (uint32_t)t);
  sab_wr32(out + 4, (uint32_t)(t >> 32));
  g_eax = S_OK;
}

static void am_GetDuration(void) {
  uint32_t out = ARG(1);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  uint64_t d = stream_duration_100ns(s);
  sab_wr32(out, (uint32_t)d);
  sab_wr32(out + 4, (uint32_t)(d >> 32));
  g_eax = S_OK;
}

static void am_Seek(void) {
  uint32_t self = ARG(0);
  uint64_t when = (uint64_t)ARG(1) | ((uint64_t)ARG(2) << 32);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  uint64_t dur = stream_duration_100ns(s);
  if (when > dur) when = dur;
  s->clock_base_ns = when * 100u;
  s->run_start_ns = am_now_ns();
  s->eos = false;
  double seconds = (double)when / 1e7;
  s->frame = avi_frame_at_time(&s->avi, seconds);
  if (s->frame >= s->frame_count)
    s->frame = s->frame_count ? s->frame_count - 1 : 0;
  s->decoded_frame = UINT32_MAX;
  s->have_frame = false;
  if (s->audio_stream) SDL_ClearAudioStream(s->audio_stream);
  s->audio_chunk = 0;
  if (s->avi.audio.present) {
    uint32_t rate = s->avi.audio.sample_rate ? s->avi.audio.sample_rate : 1;
    for (uint32_t i = 0; i < s->avi.audio_chunk_count; ++i) {
      double start = (double)avi_audio_start_sample(&s->avi, i) / (double)rate;
      if (start + 0.5 >= seconds) {
        s->audio_chunk = i;
        break;
      }
      s->audio_chunk = i + 1;
    }
  }
  g_eax = S_OK;
}

static void am_GetEndOfStreamEventHandle(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  sab_unimplemented("IAMMultiMediaStream::GetEndOfStreamEventHandle");
  g_eax = E_NOTIMPL;
}

static void am_Initialize(void) {
  uint32_t self = ARG(0);
  uint32_t type = ARG(1);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (type > STREAMTYPE_TRANSFORM) {
    g_eax = MS_E_INVALIDSTREAMTYPE;
    return;
  }
  s->initialized = true;
  g_eax = S_OK;
}

static void am_GetFilterGraph(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  sab_unimplemented("IAMMultiMediaStream::GetFilterGraph");
  g_eax = E_NOTIMPL;
}

static void am_GetFilter(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  sab_unimplemented("IAMMultiMediaStream::GetFilter");
  g_eax = E_NOTIMPL;
}

static uint32_t video_stream_new(uint32_t slot);
static uint32_t audio_stream_new(uint32_t slot);

static void am_AddMediaStream(void) {
  uint32_t self = ARG(0), object = ARG(1), purpose = ARG(2);
  uint32_t flags = ARG(3), out = ARG(4);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (!s->initialized) {
    g_eax = MS_E_NOTINIT;
    return;
  }
  if (!purpose) {
    g_eax = E_POINTER;
    return;
  }
  if (guid_equals(purpose, &MSPID_PrimaryVideo)) {
    if (s->video_added) {
      g_eax = MS_E_SOURCEALREADYDEFINED;
      return;
    }
    s->ddraw_va = object;
    s->video_va = video_stream_new((uint32_t)(s - g_streams));
    if (!s->video_va) {
      g_eax = E_OUTOFMEMORY;
      return;
    }
    s->video_added = true;
    if (out) {
      common_addref(s->video_va);
      sab_wr32(out, s->video_va);
    }
    g_eax = S_OK;
    return;
  }
  if (guid_equals(purpose, &MSPID_PrimaryAudio)) {
    if (s->audio_added) {
      g_eax = MS_E_SOURCEALREADYDEFINED;
      return;
    }
    s->audio_renderer = (flags & AMMSF_ADDDEFAULTRENDERER) != 0;
    s->audio_va = audio_stream_new((uint32_t)(s - g_streams));
    if (!s->audio_va) {
      g_eax = E_OUTOFMEMORY;
      return;
    }
    s->audio_added = true;
    if (out) {
      common_addref(s->audio_va);
      sab_wr32(out, s->audio_va);
    }
    g_eax = S_OK;
    return;
  }
  g_eax = MS_E_PURPOSEID;
}

static void am_OpenFile(void) {
  uint32_t self = ARG(0), name = ARG(1);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (!s->initialized) {
    g_eax = MS_E_NOTINIT;
    return;
  }
  if (!name) {
    g_eax = E_POINTER;
    return;
  }
  char path[4096];
  if (!video_resolve_wide_path(name, path, sizeof(path))) {
    char narrow[2048];
    video_guest_wide_to_utf8(name, narrow, sizeof(narrow));
    sab_log("amstream: cannot resolve movie path \"%s\"", narrow);
    g_eax = HRESULT_FROM_WIN32_FILE_NOT_FOUND;
    return;
  }
  g_eax = open_media(s, path);
}

static void am_OpenMoniker(void) {
  sab_unimplemented("IAMMultiMediaStream::OpenMoniker");
  g_eax = E_NOTIMPL;
}

static void am_Render(void) {
  sab_unimplemented("IAMMultiMediaStream::Render");
  g_eax = E_NOTIMPL;
}

static const struct sab_com_method amstream_methods[] = {
    {"IAMMultiMediaStream::QueryInterface", am_QueryInterface, 3 * 4},
    {"IAMMultiMediaStream::AddRef", am_AddRef, 4},
    {"IAMMultiMediaStream::Release", am_Release, 4},
    {"IMultiMediaStream::GetInformation", am_GetInformation, 3 * 4},
    {"IMultiMediaStream::GetMediaStream", am_GetMediaStream, 3 * 4},
    {"IMultiMediaStream::EnumMediaStreams", am_EnumMediaStreams, 3 * 4},
    {"IMultiMediaStream::GetState", am_GetState, 2 * 4},
    {"IMultiMediaStream::SetState", am_SetState, 2 * 4},
    {"IMultiMediaStream::GetTime", am_GetTime, 2 * 4},
    {"IMultiMediaStream::GetDuration", am_GetDuration, 2 * 4},
    {"IMultiMediaStream::Seek", am_Seek, 3 * 4},
    {"IMultiMediaStream::GetEndOfStreamEventHandle",
     am_GetEndOfStreamEventHandle, 2 * 4},
    {"IAMMultiMediaStream::Initialize", am_Initialize, 4 * 4},
    {"IAMMultiMediaStream::GetFilterGraph", am_GetFilterGraph, 2 * 4},
    {"IAMMultiMediaStream::GetFilter", am_GetFilter, 2 * 4},
    {"IAMMultiMediaStream::AddMediaStream", am_AddMediaStream, 5 * 4},
    {"IAMMultiMediaStream::OpenFile", am_OpenFile, 3 * 4},
    {"IAMMultiMediaStream::OpenMoniker", am_OpenMoniker, 4 * 4},
    {"IAMMultiMediaStream::Render", am_Render, 2 * 4},
};

#define AMSTREAM_METHOD_COUNT (sizeof(amstream_methods) / sizeof(amstream_methods[0]))
_Static_assert(AMSTREAM_METHOD_COUNT == 19, "IAMMultiMediaStream vtable");

/* ── Samples ───────────────────────────────────────────────────────────── */
static uint32_t sample_vtable(void);

static uint32_t sample_new(uint32_t stream_slot, uint32_t surface_va,
                           const int32_t* rect) {
  uint32_t slot = AM_MAX_SAMPLES;
  for (uint32_t i = 0; i < AM_MAX_SAMPLES; ++i) {
    if (!g_samples[i].used) {
      slot = i;
      break;
    }
  }
  if (slot == AM_MAX_SAMPLES) return 0;
  uint32_t vt = sample_vtable();
  uint32_t obj = object_new(vt, slot);
  if (!obj) return 0;
  struct am_sample* sam = &g_samples[slot];
  memset(sam, 0, sizeof(*sam));
  sam->used = true;
  sam->stream = stream_slot;
  sam->surface_va = surface_va;
  if (rect) {
    memcpy(sam->rect, rect, sizeof(sam->rect));
    sam->have_rect = true;
  }
  sam->current_100ns = 0;
  return obj;
}

static void destroy_sample_slot(uint32_t slot) {
  if (slot >= AM_MAX_SAMPLES) return;
  struct am_sample* sam = &g_samples[slot];
  if (sam->used && sam->surface_va) iface_release(sam->surface_va);
  memset(sam, 0, sizeof(*sam));
}

/* Creates the sample's offscreen surface through the IDirectDraw7 the game
 * passed to AddMediaStream, exactly as DirectShow's video renderer does. */
static uint32_t create_sample_surface(struct am_stream* s) {
  if (!s || !s->ddraw_va || !s->width || !s->height) return 0;
  uint32_t desc_va = sab_guest_alloc(sizeof(struct am_ddsd2), 8);
  uint32_t out_va = sab_guest_alloc(4, 4);
  if (!desc_va || !out_va) return 0;
  struct am_ddsd2* d = SAB_G2H(desc_va);
  memset(d, 0, sizeof(*d));
  d->dwSize = sizeof(*d);
  d->dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
  d->dwHeight = s->have_fmt && s->fmt_height ? s->fmt_height : s->height;
  d->dwWidth = s->have_fmt && s->fmt_width ? s->fmt_width : s->width;
  enum sab_pixel_format fmt = s->have_fmt ? s->fmt : SAB_FMT_RGB565;
  if (fmt == SAB_FMT_UNKNOWN || fmt == SAB_FMT_Z16 || fmt == SAB_FMT_Z24S8 ||
      fmt == SAB_FMT_Z32)
    fmt = SAB_FMT_RGB565;
  format_to_ddpf(fmt, &d->ddpf);
  d->ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
  sab_wr32(out_va, 0);
  uint32_t vt = sab_rd32(s->ddraw_va);
  if (!vt) return 0;
  uint32_t fn = sab_rd32(vt + 6 * 4); /* IDirectDraw7::CreateSurface */
  if (!fn) return 0;
  uint32_t args[4] = {s->ddraw_va, desc_va, out_va, 0};
  uint32_t hr = sab_call_guest(fn, 4, args);
  if ((int32_t)hr < 0) {
    sab_log("amstream: IDirectDraw7::CreateSurface failed (%08x)", hr);
    return 0;
  }
  return sab_rd32(out_va);
}

/* ── IDirectDrawMediaStream / IMediaStream ─────────────────────────────── */
static void vstream_QueryInterface(void) {
  uint32_t self = ARG(0), riid = ARG(1), out = ARG(2);
  if (!out || !riid) {
    g_eax = E_POINTER;
    return;
  }
  if (guid_equals(riid, &IID_IUnknown) ||
      guid_equals(riid, &IID_IMediaStream) ||
      guid_equals(riid, &IID_IDirectDrawMediaStream)) {
    common_addref(self);
    sab_wr32(out, self);
    g_eax = S_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = E_NOINTERFACE;
}

static void vstream_AddRef(void) { g_eax = common_addref(ARG(0)); }
static void vstream_Release(void) { g_eax = common_release(ARG(0), NULL); }

static void vstream_GetMultiMediaStream(void) {
  uint32_t out = ARG(1);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  iface_addref(s->self_va);
  sab_wr32(out, s->self_va);
  g_eax = S_OK;
}

static void vstream_GetInformation(void) {
  uint32_t self = ARG(0), purpose = ARG(1), type = ARG(2);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (purpose) memcpy(SAB_G2H(purpose), MSPID_PrimaryVideo.b, 16);
  if (type) sab_wr32(type, STREAMTYPE_READ);
  g_eax = S_OK;
}

static void vstream_SetSameFormat(void) {
  sab_unimplemented("IDirectDrawMediaStream::SetSameFormat");
  g_eax = E_NOTIMPL;
}

static void vstream_AllocateSample(void) {
  uint32_t self = ARG(0), flags = ARG(1), out = ARG(2);
  (void)flags;
  struct am_stream* s = stream_from_self(self);
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  if (!s->avi_open) {
    g_eax = MS_E_SAMPLEALLOC;
    return;
  }
  uint32_t surface = create_sample_surface(s);
  if (!surface) {
    g_eax = MS_E_SAMPLEALLOC;
    return;
  }
  uint32_t sample = sample_new((uint32_t)(s - g_streams), surface, NULL);
  if (!sample) {
    g_eax = E_OUTOFMEMORY;
    return;
  }
  sab_wr32(out, sample);
  g_eax = S_OK;
}

static void vstream_CreateSharedSample(void) {
  sab_unimplemented("IDirectDrawMediaStream::CreateSharedSample");
  g_eax = E_NOTIMPL;
}

static void vstream_SendEndOfStream(void) {
  struct am_stream* s = stream_from_self(ARG(0));
  if (s) s->eos = true;
  g_eax = S_OK;
}

static void fill_ddsd(struct am_stream* s, struct am_ddsd* d) {
  memset(d, 0, sizeof(*d));
  d->dwSize = sizeof(*d);
  d->dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
  d->dwHeight = s->have_fmt && s->fmt_height ? s->fmt_height : s->height;
  d->dwWidth = s->have_fmt && s->fmt_width ? s->fmt_width : s->width;
  enum sab_pixel_format fmt = s->have_fmt ? s->fmt : SAB_FMT_RGB565;
  if (fmt == SAB_FMT_UNKNOWN) fmt = SAB_FMT_RGB565;
  format_to_ddpf(fmt, &d->ddpf);
  d->ddsCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
}

static void vstream_GetFormat(void) {
  uint32_t self = ARG(0);
  uint32_t current = ARG(1), palette = ARG(2), desired = ARG(3);
  uint32_t ret_flags = ARG(4);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  struct am_ddsd d;
  fill_ddsd(s, &d);
  if (current) memcpy(SAB_G2H(current), &d, sizeof(d));
  if (palette) sab_wr32(palette, 0);
  if (desired) memcpy(SAB_G2H(desired), &d, sizeof(d));
  if (ret_flags) sab_wr32(ret_flags, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH);
  g_eax = S_OK;
}

static void vstream_SetFormat(void) {
  uint32_t self = ARG(0), desc_va = ARG(1);
  struct am_stream* s = stream_from_self(self);
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (!desc_va) {
    g_eax = E_POINTER;
    return;
  }
  struct am_ddsd d;
  memcpy(&d, SAB_G2H(desc_va), sizeof(d));
  if (d.dwSize != sizeof(d)) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (d.dwFlags & DDSD_WIDTH) s->fmt_width = d.dwWidth;
  if (d.dwFlags & DDSD_HEIGHT) s->fmt_height = d.dwHeight;
  if (d.dwFlags & DDSD_PIXELFORMAT)
    s->fmt = ddpf_to_format(&d.ddpf);
  s->have_fmt = true;
  g_eax = S_OK;
}

static void vstream_GetDirectDraw(void) {
  uint32_t self = ARG(0), out = ARG(1);
  struct am_stream* s = stream_from_self(self);
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  if (s->ddraw_va) iface_addref(s->ddraw_va);
  sab_wr32(out, s->ddraw_va);
  g_eax = S_OK;
}

static void vstream_SetDirectDraw(void) {
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s) {
    g_eax = E_INVALIDARG;
    return;
  }
  s->ddraw_va = ARG(1);
  g_eax = S_OK;
}

static void vstream_CreateSample(void) {
  uint32_t self = ARG(0), surface = ARG(1), rect_va = ARG(2);
  uint32_t out = ARG(4);
  struct am_stream* s = stream_from_self(self);
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  int32_t rect[4];
  const int32_t* rp = NULL;
  if (rect_va) {
    memcpy(rect, SAB_G2H(rect_va), sizeof(rect));
    rp = rect;
  }
  if (!surface) {
    surface = create_sample_surface(s);
    if (!surface) {
      g_eax = MS_E_SAMPLEALLOC;
      return;
    }
  } else {
    iface_addref(surface);
  }
  uint32_t sample = sample_new((uint32_t)(s - g_streams), surface, rp);
  if (!sample) {
    g_eax = E_OUTOFMEMORY;
    return;
  }
  sab_wr32(out, sample);
  g_eax = S_OK;
}

static void vstream_GetTimePerFrame(void) {
  uint32_t out = ARG(1);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  uint64_t t = (uint64_t)(s->period * 1e7);
  sab_wr32(out, (uint32_t)t);
  sab_wr32(out + 4, (uint32_t)(t >> 32));
  g_eax = S_OK;
}

static const struct sab_com_method am_video_methods[] = {
    {"IDirectDrawMediaStream::QueryInterface", vstream_QueryInterface, 3 * 4},
    {"IDirectDrawMediaStream::AddRef", vstream_AddRef, 4},
    {"IDirectDrawMediaStream::Release", vstream_Release, 4},
    {"IMediaStream::GetMultiMediaStream", vstream_GetMultiMediaStream, 2 * 4},
    {"IMediaStream::GetInformation", vstream_GetInformation, 3 * 4},
    {"IMediaStream::SetSameFormat", vstream_SetSameFormat, 3 * 4},
    {"IDirectDrawMediaStream::AllocateSample", vstream_AllocateSample, 3 * 4},
    {"IMediaStream::CreateSharedSample", vstream_CreateSharedSample, 4 * 4},
    {"IMediaStream::SendEndOfStream", vstream_SendEndOfStream, 2 * 4},
    {"IDirectDrawMediaStream::GetFormat", vstream_GetFormat, 5 * 4},
    {"IDirectDrawMediaStream::SetFormat", vstream_SetFormat, 3 * 4},
    {"IDirectDrawMediaStream::GetDirectDraw", vstream_GetDirectDraw, 2 * 4},
    {"IDirectDrawMediaStream::SetDirectDraw", vstream_SetDirectDraw, 2 * 4},
    {"IDirectDrawMediaStream::CreateSample", vstream_CreateSample, 5 * 4},
    {"IDirectDrawMediaStream::GetTimePerFrame", vstream_GetTimePerFrame, 2 * 4},
};
#define AM_VIDEO_METHOD_COUNT \
  (sizeof(am_video_methods) / sizeof(am_video_methods[0]))
_Static_assert(AM_VIDEO_METHOD_COUNT == 15, "IDirectDrawMediaStream vtable");

static uint32_t video_stream_new(uint32_t slot) {
  static uint32_t vtable;
  uint32_t vt = make_vtable(am_video_methods, AM_VIDEO_METHOD_COUNT, &vtable);
  return object_new(vt, slot);
}

/* ── IAudioMediaStream ─────────────────────────────────────────────────── */
static void astream_QueryInterface(void) {
  uint32_t self = ARG(0), riid = ARG(1), out = ARG(2);
  if (!out || !riid) {
    g_eax = E_POINTER;
    return;
  }
  if (guid_equals(riid, &IID_IUnknown) ||
      guid_equals(riid, &IID_IMediaStream) ||
      guid_equals(riid, &IID_IAudioMediaStream)) {
    common_addref(self);
    sab_wr32(out, self);
    g_eax = S_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = E_NOINTERFACE;
}

static void astream_AddRef(void) { g_eax = common_addref(ARG(0)); }
static void astream_Release(void) { g_eax = common_release(ARG(0), NULL); }

static void astream_GetMultiMediaStream(void) {
  uint32_t out = ARG(1);
  struct am_stream* s = stream_from_self(ARG(0));
  if (!s || !out) {
    g_eax = E_POINTER;
    return;
  }
  iface_addref(s->self_va);
  sab_wr32(out, s->self_va);
  g_eax = S_OK;
}

static void astream_GetInformation(void) {
  uint32_t purpose = ARG(1), type = ARG(2);
  if (!stream_from_self(ARG(0))) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (purpose) memcpy(SAB_G2H(purpose), MSPID_PrimaryAudio.b, 16);
  if (type) sab_wr32(type, STREAMTYPE_READ);
  g_eax = S_OK;
}

static void astream_NotImplemented(void) {
  sab_unimplemented("IAudioMediaStream method");
  g_eax = E_NOTIMPL;
}

static void astream_AllocateSample(void) {
  uint32_t out = ARG(2);
  if (out) sab_wr32(out, 0);
  sab_unimplemented("IAudioMediaStream::AllocateSample");
  g_eax = E_NOTIMPL;
}

static void astream_SendEndOfStream(void) { g_eax = S_OK; }

static const struct sab_com_method am_audio_methods[] = {
    {"IAudioMediaStream::QueryInterface", astream_QueryInterface, 3 * 4},
    {"IAudioMediaStream::AddRef", astream_AddRef, 4},
    {"IAudioMediaStream::Release", astream_Release, 4},
    {"IMediaStream::GetMultiMediaStream", astream_GetMultiMediaStream, 2 * 4},
    {"IMediaStream::GetInformation", astream_GetInformation, 3 * 4},
    {"IMediaStream::SetSameFormat", astream_NotImplemented, 3 * 4},
    {"IMediaStream::AllocateSample", astream_AllocateSample, 3 * 4},
    {"IMediaStream::CreateSharedSample", astream_NotImplemented, 4 * 4},
    {"IMediaStream::SendEndOfStream", astream_SendEndOfStream, 2 * 4},
    {"IAudioMediaStream::GetFormat", astream_NotImplemented, 2 * 4},
    {"IAudioMediaStream::SetFormat", astream_NotImplemented, 2 * 4},
    {"IAudioMediaStream::CreateSample", astream_NotImplemented, 4 * 4},
};
#define AM_AUDIO_METHOD_COUNT \
  (sizeof(am_audio_methods) / sizeof(am_audio_methods[0]))
_Static_assert(AM_AUDIO_METHOD_COUNT == 12, "IAudioMediaStream vtable");

static uint32_t audio_stream_new(uint32_t slot) {
  static uint32_t vtable;
  uint32_t vt = make_vtable(am_audio_methods, AM_AUDIO_METHOD_COUNT, &vtable);
  return object_new(vt, slot);
}

/* ── IDirectDrawStreamSample / IStreamSample ───────────────────────────── */
static void sample_QueryInterface(void) {
  uint32_t self = ARG(0), riid = ARG(1), out = ARG(2);
  if (!out || !riid) {
    g_eax = E_POINTER;
    return;
  }
  if (guid_equals(riid, &IID_IUnknown) ||
      guid_equals(riid, &IID_IStreamSample) ||
      guid_equals(riid, &IID_IDirectDrawStreamSample)) {
    common_addref(self);
    sab_wr32(out, self);
    g_eax = S_OK;
    return;
  }
  sab_wr32(out, 0);
  g_eax = E_NOINTERFACE;
}

static void sample_AddRef(void) { g_eax = common_addref(ARG(0)); }
static void sample_Release(void) {
  g_eax = common_release(ARG(0), destroy_sample_slot);
}

static void sample_GetMediaStream(void) {
  uint32_t out = ARG(1);
  struct am_sample* sam = sample_from_self(ARG(0));
  if (!sam || !out || sam->stream >= AM_MAX_STREAMS) {
    g_eax = E_POINTER;
    return;
  }
  struct am_stream* s = &g_streams[sam->stream];
  if (!s->used) {
    g_eax = MS_E_NOSTREAM;
    return;
  }
  iface_addref(s->video_va);
  sab_wr32(out, s->video_va);
  g_eax = S_OK;
}

static void write_64(uint32_t va, uint64_t value) {
  if (!va) return;
  sab_wr32(va, (uint32_t)value);
  sab_wr32(va + 4, (uint32_t)(value >> 32));
}

static void sample_GetSampleTimes(void) {
  struct am_sample* sam = sample_from_self(ARG(0));
  if (!sam) {
    g_eax = E_INVALIDARG;
    return;
  }
  write_64(ARG(1), sam->start_100ns);
  write_64(ARG(2), sam->end_100ns);
  write_64(ARG(3), sam->current_100ns);
  g_eax = S_OK;
}

static void sample_SetSampleTimes(void) {
  struct am_sample* sam = sample_from_self(ARG(0));
  if (!sam) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (!ARG(1) || !ARG(2)) {
    g_eax = E_POINTER;
    return;
  }
  sam->start_100ns = (uint64_t)sab_rd32(ARG(1)) |
                     ((uint64_t)sab_rd32(ARG(1) + 4) << 32);
  sam->end_100ns = (uint64_t)sab_rd32(ARG(2)) |
                   ((uint64_t)sab_rd32(ARG(2) + 4) << 32);
  g_eax = S_OK;
}

static void sleep_ns(uint64_t ns) {
  struct timespec ts;
  ts.tv_sec = (time_t)(ns / 1000000000ull);
  ts.tv_nsec = (long)(ns % 1000000000ull);
  nanosleep(&ts, NULL);
}

/* Blocks until the stream clock reaches `due_ns`, pumping window events. */
static void wait_until(struct am_stream* s, uint64_t due_ns) {
  for (;;) {
    uint64_t t = stream_time_ns(s);
    if (t >= due_ns) return;
    sab_pump_events();
    uint64_t left = due_ns - t;
    sleep_ns(left < 2000000ull ? left : 2000000ull);
  }
}

static uint32_t sample_update_once(struct am_stream* s, struct am_sample* sam,
                                   uint32_t flags) {
  (void)flags;
  if (!s || !s->avi_open) return MS_E_NOTRUNNING;
  if (s->eos) {
    if (flags & SSUPDATE_CONTINUOUS) {
      s->frame = 0;
      s->decoded_frame = UINT32_MAX;
      s->have_frame = false;
      s->eos = false;
      s->clock_base_ns = 0;
      s->run_start_ns = am_now_ns();
      s->audio_chunk = 0;
      if (s->audio_stream) SDL_ClearAudioStream(s->audio_stream);
    } else {
      return MS_S_ENDOFSTREAM;
    }
  }
  if (s->state != STREAMSTATE_RUN) return MS_E_NOTRUNNING;
  uint32_t f = s->frame;
  if (f >= s->frame_count) {
    s->eos = true;
    return MS_S_ENDOFSTREAM;
  }
  uint64_t due_ns = (uint64_t)((double)f * s->period * 1e9);
  wait_until(s, due_ns);
  /* Feed audio for the time we just spent waiting before decoding video, so a
   * long Cinepak frame does not starve the audio device. */
  feed_audio(s, (double)stream_time_ns(s) / 1e9);

  if (!ensure_frame(s, f)) {
    s->frame = f + 1;
    if (s->frame >= s->frame_count) s->eos = true;
    return S_OK;
  }
  struct sab_surface* surf = sab_surface_from_guest(sam->surface_va);
  if (!surf) {
    sab_unimplemented("amstream: sample surface is not a DirectDraw surface");
    return MS_E_SAMPLEALLOC;
  }
  blit_rgba(surf, s->rgba, s->width, s->height,
            sam->have_rect ? sam->rect : NULL);
  sam->start_100ns = (uint64_t)((double)f * s->period * 1e7);
  sam->end_100ns = (uint64_t)((double)(f + 1) * s->period * 1e7);
  sam->current_100ns = stream_time_ns(s) / 100u;
  s->frame = f + 1;
  feed_audio(s, (double)stream_time_ns(s) / 1e9);
  if (s->frame >= s->frame_count) s->eos = true;
  return S_OK;
}

static void sample_Update(void) {
  uint32_t self = ARG(0), flags = ARG(1), event = ARG(2);
  struct am_sample* sam = sample_from_self(self);
  if (!sam || sam->stream >= AM_MAX_STREAMS) {
    g_eax = E_INVALIDARG;
    return;
  }
  struct am_stream* s = &g_streams[sam->stream];
  if (!s->used) {
    g_eax = MS_E_NOTRUNNING;
    return;
  }
  uint32_t hr = sample_update_once(s, sam, flags);
  if ((flags & SSUPDATE_ASYNC) && event) {
    uint32_t set_event = sab_lookup_export("KERNEL32.DLL", "SetEvent", 0);
    if (set_event) {
      uint32_t args[1] = {event};
      sab_call_guest(set_event, 1, args);
    }
  }
  g_eax = hr;
}

static void sample_CompletionStatus(void) {
  struct am_sample* sam = sample_from_self(ARG(0));
  if (!sam || sam->stream >= AM_MAX_STREAMS || !g_streams[sam->stream].used) {
    g_eax = E_INVALIDARG;
    return;
  }
  g_eax = S_OK; /* Update is synchronous in this runtime. */
}

static void sample_GetSurface(void) {
  uint32_t self = ARG(0), out = ARG(1), rect_va = ARG(2);
  struct am_sample* sam = sample_from_self(self);
  if (!sam || !out) {
    g_eax = E_POINTER;
    return;
  }
  if (sam->surface_va) iface_addref(sam->surface_va);
  sab_wr32(out, sam->surface_va);
  if (rect_va) {
    int32_t r[4] = {0, 0, 0, 0};
    if (sam->have_rect) memcpy(r, sam->rect, sizeof(r));
    memcpy(SAB_G2H(rect_va), r, sizeof(r));
  }
  g_eax = S_OK;
}

static void sample_SetRect(void) {
  struct am_sample* sam = sample_from_self(ARG(0));
  if (!sam) {
    g_eax = E_INVALIDARG;
    return;
  }
  if (ARG(1)) {
    memcpy(sam->rect, SAB_G2H(ARG(1)), sizeof(sam->rect));
    sam->have_rect = true;
  } else {
    sam->have_rect = false;
  }
  g_eax = S_OK;
}

static const struct sab_com_method am_sample_methods[] = {
    {"IDirectDrawStreamSample::QueryInterface", sample_QueryInterface, 3 * 4},
    {"IDirectDrawStreamSample::AddRef", sample_AddRef, 4},
    {"IDirectDrawStreamSample::Release", sample_Release, 4},
    {"IStreamSample::GetMediaStream", sample_GetMediaStream, 2 * 4},
    {"IStreamSample::GetSampleTimes", sample_GetSampleTimes, 4 * 4},
    {"IStreamSample::SetSampleTimes", sample_SetSampleTimes, 3 * 4},
    {"IStreamSample::Update", sample_Update, 5 * 4},
    {"IStreamSample::CompletionStatus", sample_CompletionStatus, 3 * 4},
    {"IDirectDrawStreamSample::GetSurface", sample_GetSurface, 3 * 4},
    {"IDirectDrawStreamSample::SetRect", sample_SetRect, 2 * 4},
};
#define AM_SAMPLE_METHOD_COUNT \
  (sizeof(am_sample_methods) / sizeof(am_sample_methods[0]))
_Static_assert(AM_SAMPLE_METHOD_COUNT == 10,
               "IDirectDrawStreamSample vtable");

static uint32_t sample_vtable(void) {
  static uint32_t vtable;
  return make_vtable(am_sample_methods, AM_SAMPLE_METHOD_COUNT, &vtable);
}

/* ── Creation export ───────────────────────────────────────────────────── */
static uint32_t amstream_create(uint32_t riid, uint32_t out) {
  if (!riid || !out) return E_POINTER;
  sab_wr32(out, 0);
  if (!guid_equals(riid, &IID_IUnknown) &&
      !guid_equals(riid, &IID_IMultiMediaStream) &&
      !guid_equals(riid, &IID_IAMMultiMediaStream))
    return E_NOINTERFACE;
  uint32_t slot = AM_MAX_STREAMS;
  for (uint32_t i = 0; i < AM_MAX_STREAMS; ++i) {
    if (!g_streams[i].used) {
      slot = i;
      break;
    }
  }
  if (slot == AM_MAX_STREAMS) {
    sab_log("amstream: no free stream slots (movies never released?)");
    return E_OUTOFMEMORY;
  }
  static uint32_t vtable;
  uint32_t vt =
      make_vtable(amstream_methods, AMSTREAM_METHOD_COUNT, &vtable);
  uint32_t obj = object_new(vt, slot);
  if (!obj) return E_OUTOFMEMORY;
  struct am_stream* s = &g_streams[slot];
  memset(s, 0, sizeof(*s));
  s->used = true;
  s->refs = 1;
  s->self_va = obj;
  s->state = STREAMSTATE_STOP;
  s->decoded_frame = UINT32_MAX;
  sab_wr32(out, obj);
  return S_OK;
}

static void am_create_bridge(void) {
  uint32_t riid = ARG(0), out = ARG(1);
  g_eax = amstream_create(riid, out);
  g_edx = 0;
}

void video_register_amstream(void) {
  static const struct sab_export amstream_exports[] = {
      {"SAB_AMSTREAM", "CreateAMMultiMediaStream", 0, am_create_bridge, 8},
  };
  sab_register_exports(amstream_exports,
                       sizeof(amstream_exports) / sizeof(amstream_exports[0]));
}
