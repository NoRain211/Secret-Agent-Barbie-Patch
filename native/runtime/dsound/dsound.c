/* DirectSound 7 on SDL3.
 *
 * The game imports DSOUND.DLL ordinal 1 (DirectSoundCreate) and talks to the
 * IDirectSound / IDirectSoundBuffer COM interfaces in guest memory. Objects
 * are guest structures whose vtable holds synthetic VAs (sab_com_new); all
 * host state hangs off a slot index stored in the object's extra dword, never
 * a host pointer.
 *
 * One SDL3 audio stream mixes every playing secondary buffer into 44100 Hz
 * stereo float. The stream callback advances the per-buffer cursors, so
 * GetCurrentPosition keeps moving in real time exactly like hardware. When no
 * audio device can be opened the same cursors advance from the monotonic
 * clock whenever the guest calls into the API.
 */
#include "dsound_abi.h"
#include "dsound_internal.h"
#include "mixer.h"

#include <SDL3/SDL.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DS_MAX_OBJECTS 32
#define DS_MAX_BUFFERS 256
#define DS_PRIMARY_BYTES 65536u
#define DS_MAX_NOTIFY 8
#define DS_WRITE_CURSOR_LEAD 0.015 /* the write cursor leads the play cursor by 15 ms */
#define DS_CALLBACK_FRAMES 2048

struct ds_data {
  uint32_t va;
  uint32_t bytes;
  uint8_t* host;
  int refs;
};

struct ds_object {
  int used;
  int refs;
  uint32_t guest;  /* IDirectSound object */
  uint32_t guest8; /* IDirectSound8 object (QueryInterface) */
  uint32_t hwnd;
  uint32_t level;
  uint32_t speaker;
  uint32_t primary; /* buffer slot, 0 when none created yet */
};

struct ds_buf {
  int used;
  int refs;
  uint32_t guest; /* IDirectSoundBuffer object */
  uint32_t guest3d;
  uint32_t guest_notify;
  uint32_t guest_listener;
  uint32_t owner; /* ds_object slot */
  int is_primary;
  uint32_t caps;
  struct ds_data* data;

  uint16_t channels;
  uint16_t bits;
  uint32_t rate;
  uint32_t block_align;
  uint32_t frequency; /* 0 = original rate */
  int32_t volume;
  int32_t pan;

  int playing;
  int looping;
  double pos; /* fractional source frame cursor */

  /* IDirectSound3DBuffer parameters */
  float p3[3], v3[3], cone[3];
  uint32_t cone_in, cone_out;
  int32_t cone_volume;
  float min_dist, max_dist;
  uint32_t mode3d;

  /* IDirectSound3DListener parameters (primary buffer only) */
  float l_pos[3], l_vel[3], l_front[3], l_top[3];
  float l_distance, l_rolloff, l_doppler;

  /* IDirectSoundNotify requests (events are guest handles we cannot signal) */
  uint32_t notify_count;
  uint32_t notify_offset[DS_MAX_NOTIFY];
  uint32_t notify_event[DS_MAX_NOTIFY];
};

static SDL_Mutex* g_lock;
static SDL_AudioStream* g_stream;
static int g_audio_failed;
static int g_no_device;
static uint64_t g_last_ns;
static uint64_t g_last_callback_ns;
static int g_stall_logged;

static struct ds_object g_objects[DS_MAX_OBJECTS];
static struct ds_buf g_buffers[DS_MAX_BUFFERS];

static uint32_t g_vt_dsound, g_vt_dsound8, g_vt_buffer, g_vt_3dbuffer, g_vt_listener, g_vt_notify;

/* ── Small helpers ─────────────────────────────────────────────────────── */
static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void ds_lock(void) {
  if (g_lock) SDL_LockMutex(g_lock);
}

static void ds_unlock(void) {
  if (g_lock) SDL_UnlockMutex(g_lock);
}

static float rd_f32(uint32_t va) {
  uint32_t v = sab_rd32(va);
  float f;
  memcpy(&f, &v, sizeof f);
  return f;
}

static void wr_f32(uint32_t va, float f) {
  uint32_t v;
  memcpy(&v, &f, sizeof v);
  sab_wr32(va, v);
}

static int iid_is(uint32_t va, const uint8_t id[16]) {
  if (va == 0) return 0;
  return memcmp(SAB_G2H(va), id, 16) == 0;
}

static uint32_t slot_of_object(const struct ds_object* o) {
  return (uint32_t)(o - g_objects) + 1u;
}

static uint32_t slot_of_buffer(const struct ds_buf* b) {
  return (uint32_t)(b - g_buffers) + 1u;
}

static struct ds_object* obj_from_this(uint32_t this_va) {
  uint32_t slot;
  struct ds_object* o;
  if (this_va == 0) return NULL;
  slot = sab_rd32(this_va + 4);
  if (slot == 0 || slot > DS_MAX_OBJECTS) return NULL;
  o = &g_objects[slot - 1];
  return o->used ? o : NULL;
}

static struct ds_buf* buf_from_this(uint32_t this_va) {
  uint32_t slot;
  struct ds_buf* b;
  if (this_va == 0) return NULL;
  slot = sab_rd32(this_va + 4);
  if (slot == 0 || slot > DS_MAX_BUFFERS) return NULL;
  b = &g_buffers[slot - 1];
  return b->used ? b : NULL;
}

static uint32_t alloc_object_slot(void) {
  for (uint32_t i = 0; i < DS_MAX_OBJECTS; ++i) {
    if (!g_objects[i].used) {
      memset(&g_objects[i], 0, sizeof g_objects[i]);
      g_objects[i].used = 1;
      g_objects[i].speaker = DSSPEAKER_COMBINED(DSSPEAKER_STEREO, DSSPEAKER_GEOMETRY_WIDE);
      return i + 1;
    }
  }
  return 0;
}

static uint32_t alloc_buffer_slot(void) {
  for (uint32_t i = 0; i < DS_MAX_BUFFERS; ++i) {
    if (!g_buffers[i].used) {
      memset(&g_buffers[i], 0, sizeof g_buffers[i]);
      return i + 1;
    }
  }
  return 0;
}

static uint32_t make_template(const struct sab_com_method* methods, size_t count) {
  uint32_t obj = sab_com_new(methods, count, 0);
  return obj ? sab_rd32(obj) : 0;
}

static uint32_t ensure_vtable(uint32_t* cache, const struct sab_com_method* methods, size_t count) {
  if (*cache == 0) *cache = make_template(methods, count);
  return *cache;
}

static uint32_t new_interface(uint32_t vtable, uint32_t slot) {
  uint32_t obj;
  if (vtable == 0) return 0;
  obj = sab_guest_alloc(8, 8);
  if (obj == 0) return 0;
  sab_wr32(obj, vtable);
  sab_wr32(obj + 4, slot);
  return obj;
}

/* ── Buffers and sample data ───────────────────────────────────────────── */
static struct ds_data* data_new(uint32_t bytes) {
  struct ds_data* d = (struct ds_data*)calloc(1, sizeof *d);
  if (!d) return NULL;
  d->va = sab_guest_alloc(bytes, 16);
  if (d->va == 0) {
    free(d);
    return NULL;
  }
  d->bytes = bytes;
  d->host = (uint8_t*)SAB_G2H(d->va);
  d->refs = 1;
  return d;
}

static void data_unref(struct ds_data* d) {
  if (!d) return;
  if (--d->refs > 0) return;
  sab_guest_free(d->va);
  free(d);
}

static uint32_t buf_frames(const struct ds_buf* b) {
  if (!b->data || b->block_align == 0) return 0;
  return b->data->bytes / b->block_align;
}

static double buf_effective_rate(const struct ds_buf* b) {
  return (double)(b->frequency ? b->frequency : b->rate);
}

static int32_t parse_wfx(uint32_t va, struct ds_buf* b) {
  uint16_t tag, channels, bits;
  uint32_t rate;

  if (va == 0) return DSERR_INVALIDPARAM;
  tag = sab_rd16(va + 0);
  channels = sab_rd16(va + 2);
  rate = sab_rd32(va + 4);
  bits = sab_rd16(va + 14);

  if (tag != WAVE_FORMAT_PCM) return DSERR_BADFORMAT;
  if (channels == 0 || channels > 2) return DSERR_BADFORMAT;
  if (bits != 8 && bits != 16) return DSERR_BADFORMAT;
  if (rate < DSBFREQUENCY_MIN || rate > DSBFREQUENCY_MAX) return DSERR_BADFORMAT;

  b->channels = channels;
  b->bits = bits;
  b->rate = rate;
  b->block_align = (uint32_t)channels * (uint32_t)(bits / 8u);
  return DS_OK;
}

/* ── 3D ────────────────────────────────────────────────────────────────── */
static const struct ds_buf* find_listener_locked(void) {
  for (uint32_t i = 0; i < DS_MAX_BUFFERS; ++i) {
    if (g_buffers[i].used && g_buffers[i].is_primary) return &g_buffers[i];
  }
  return NULL;
}

/* Simple DirectSound-like model: inverse distance rolloff towards min/max
 * distance and left/right placement from the X offset relative to the
 * listener. Full HRTF is out of scope. */
static void buffer_3d_gains_locked(const struct ds_buf* b, float* attenuation, float* pan) {
  const struct ds_buf* listener = find_listener_locked();
  float lx = 0.0f, ly = 0.0f, lz = 0.0f, distance_factor = 1.0f, rolloff = 1.0f;
  float dx, dy, dz, distance;

  *attenuation = 1.0f;
  *pan = (float)b->pan / 10000.0f;

  if (listener) {
    lx = listener->l_pos[0];
    ly = listener->l_pos[1];
    lz = listener->l_pos[2];
    distance_factor = listener->l_distance > 0.0f ? listener->l_distance : 1.0f;
    rolloff = listener->l_rolloff;
  }
  if (b->mode3d == DS3DMODE_DISABLE) return;

  if (b->mode3d == DS3DMODE_NORMAL) {
    dx = b->p3[0] - lx;
    dy = b->p3[1] - ly;
    dz = b->p3[2] - lz;
  } else {
    dx = b->p3[0];
    dy = b->p3[1];
    dz = b->p3[2];
  }
  distance = sqrtf(dx * dx + dy * dy + dz * dz) * distance_factor;

  if (distance > b->min_dist) {
    float denom = b->min_dist + rolloff * (distance - b->min_dist);
    *attenuation = denom > 0.0f ? b->min_dist / denom : 0.0f;
    if (*attenuation < 0.0f) *attenuation = 0.0f;
  }
  if ((b->caps & DSBCAPS_MUTE3DATMAXDISTANCE) && distance >= b->max_dist) *attenuation = 0.0f;
  if (distance > 0.0001f) {
    float p = dx / distance * 0.8f;
    if (p < -1.0f) p = -1.0f;
    if (p > 1.0f) p = 1.0f;
    *pan = p;
  }
}

/* ── Mixing ────────────────────────────────────────────────────────────── */
static int write_primary_mode_locked(void) {
  for (uint32_t i = 0; i < DS_MAX_OBJECTS; ++i) {
    if (g_objects[i].used && g_objects[i].level == DSSCL_WRITEPRIMARY) return 1;
  }
  return 0;
}

static void mix_locked(float* out, int frames) {
  struct ds_mix_source srcs[DS_MAX_BUFFERS];
  struct ds_mix_source* list[DS_MAX_BUFFERS];
  struct ds_buf* refs[DS_MAX_BUFFERS];
  int count = 0;
  int write_primary = write_primary_mode_locked();
  float master = 1.0f;

  for (uint32_t i = 0; i < DS_MAX_BUFFERS; ++i) {
    if (g_buffers[i].used && g_buffers[i].is_primary) {
      master = ds_mix_volume_gain(g_buffers[i].volume);
      break;
    }
  }

  for (uint32_t i = 0; i < DS_MAX_BUFFERS; ++i) {
    struct ds_buf* b = &g_buffers[i];
    float gain, pan;
    uint32_t total;

    if (!b->used || !b->playing || !b->data) continue;
    if (!!b->is_primary != write_primary) continue;
    total = buf_frames(b);
    if (total == 0) continue;

    gain = ds_mix_volume_gain(b->volume);
    pan = (float)b->pan / 10000.0f;
    if (b->caps & DSBCAPS_CTRL3D) {
      float att, p3;
      buffer_3d_gains_locked(b, &att, &p3);
      gain *= att;
      pan = p3;
    }
    if (b->is_primary) {
      /* The primary is written by the game at the mix format; its volume is
       * applied once as the master gain below. */
      gain = 1.0f;
      pan = 0.0f;
    }

    memset(&srcs[count], 0, sizeof srcs[count]);
    srcs[count].data = b->data->host;
    srcs[count].frames = total;
    srcs[count].fmt.channels = b->channels;
    srcs[count].fmt.bits = b->bits;
    srcs[count].pos = b->pos;
    srcs[count].step = buf_effective_rate(b) / (double)DS_MIX_OUT_RATE;
    srcs[count].gain = gain;
    srcs[count].pan = pan;
    srcs[count].looping = b->looping != 0;
    srcs[count].playing = b->playing != 0;
    list[count] = &srcs[count];
    refs[count] = b;
    ++count;
  }

  ds_mix_run(list, count, out, frames);

  for (int i = 0; i < count; ++i) {
    refs[i]->pos = srcs[i].pos;
    refs[i]->playing = srcs[i].playing ? 1 : 0;
    if (!srcs[i].playing) refs[i]->looping = 0;
  }

  for (int i = 0; i < frames * DS_MIX_OUT_CHANNELS; ++i) {
    float v = out[i] * master;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    out[i] = v;
  }
}

static void SDLCALL mix_callback(void* userdata, SDL_AudioStream* stream, int additional, int total) {
  static float scratch[DS_CALLBACK_FRAMES * DS_MIX_OUT_CHANNELS];
  int frame_bytes = DS_MIX_OUT_CHANNELS * (int)sizeof(float);
  int remaining;

  (void)userdata;
  (void)total;
  if (additional <= 0) return;
  remaining = additional / frame_bytes;

  while (remaining > 0) {
    int n = remaining > DS_CALLBACK_FRAMES ? DS_CALLBACK_FRAMES : remaining;
    ds_lock();
    g_last_callback_ns = now_ns();
    mix_locked(scratch, n);
    ds_unlock();
    if (!SDL_PutAudioStreamData(stream, scratch, n * frame_bytes)) break;
    remaining -= n;
  }
}

/* ── Device lifecycle ──────────────────────────────────────────────────── */
static void open_audio_device(void) {
  SDL_AudioSpec spec;
  SDL_AudioStream* stream;

  ds_lock();
  if (g_stream || g_audio_failed || g_no_device) {
    ds_unlock();
    return;
  }
  ds_unlock();

  if (!SDL_WasInit(SDL_INIT_AUDIO)) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      sab_log("dsound: SDL_InitSubSystem(audio) failed: %s", SDL_GetError());
      ds_lock();
      g_audio_failed = 1;
      ds_unlock();
      return;
    }
  }

  memset(&spec, 0, sizeof spec);
  spec.format = SDL_AUDIO_F32;
  spec.channels = DS_MIX_OUT_CHANNELS;
  spec.freq = DS_MIX_OUT_RATE;

  stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, mix_callback, NULL);
  if (!stream) {
    sab_log("dsound: no audio device (%s); buffers will advance on a timer", SDL_GetError());
    ds_lock();
    g_audio_failed = 1;
    ds_unlock();
    return;
  }

  ds_lock();
  g_stream = stream;
  g_last_ns = now_ns();
  g_last_callback_ns = g_last_ns;
  ds_unlock();
  /* Streams opened through SDL_OpenAudioDeviceStream start paused. */
  SDL_ResumeAudioStreamDevice(stream);
  sab_log("dsound: audio device open at %d Hz stereo float", DS_MIX_OUT_RATE);
}

/* Advances cursors from the monotonic clock when no audio device is pulling
 * the mixer. Also keeps the clock fresh while a device is running so a later
 * device failure cannot make one huge jump. */
static void pump_locked(void) {
  uint64_t now = now_ns();
  double dt;

  /* The callback advances the cursors while the device pulls. A device that
   * opened but has not asked for audio for half a second is treated like a
   * missing device so streaming games cannot deadlock waiting for it. */
  if (g_stream && now - g_last_callback_ns < 500000000ull) {
    g_last_ns = now;
    return;
  }
  if (g_stream && !g_stall_logged) {
    g_stall_logged = 1;
    sab_log("dsound: audio device stopped pulling; advancing buffers on the clock");
  }

  dt = (double)(now - g_last_ns) / 1e9;
  g_last_ns = now;
  if (dt <= 0.0) return;
  if (dt > 0.25) dt = 0.25;

  for (uint32_t i = 0; i < DS_MAX_BUFFERS; ++i) {
    struct ds_buf* b = &g_buffers[i];
    uint32_t total;
    if (!b->used || !b->playing) continue;
    total = buf_frames(b);
    if (total == 0) continue;
    b->pos += buf_effective_rate(b) * dt;
    if (b->pos >= (double)total) {
      if (b->looping) {
        b->pos = fmod(b->pos, (double)total);
      } else {
        b->playing = 0;
        b->looping = 0;
        b->pos = 0.0;
      }
    }
  }
}

static void buffer_destroy_locked(struct ds_buf* b) {
  if (b->is_primary && b->owner != 0 && b->owner <= DS_MAX_OBJECTS && g_objects[b->owner - 1].used) {
    struct ds_object* o = &g_objects[b->owner - 1];
    if (o->primary == slot_of_buffer(b)) o->primary = 0;
  }
  b->playing = 0;
  b->looping = 0;
  b->pos = 0.0;
  data_unref(b->data);
  b->data = NULL;
  b->guest = b->guest3d = b->guest_notify = b->guest_listener = 0;
  b->used = 0;
  b->refs = 0;
}

/* ── IDirectSound ──────────────────────────────────────────────────────── */
static void dsound_qi(void) {
  static const uint8_t iid_unknown[16] = DS_IID_UNKNOWN_BYTES;
  static const uint8_t iid_dsound[16] = DS_IID_DSOUND_BYTES;
  static const uint8_t iid_dsound8[16] = DS_IID_DSOUND8_BYTES;
  struct ds_object* o = obj_from_this(ARG(0));
  uint32_t riid = ARG(1), ppv = ARG(2), result = 0;
  int32_t hr = DS_E_NOINTERFACE;

  if (!o || ppv == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  ds_lock();
  if (iid_is(riid, iid_unknown) || iid_is(riid, iid_dsound)) {
    result = ARG(0);
    o->refs++;
    hr = DS_OK;
  } else if (iid_is(riid, iid_dsound8)) {
    if (o->guest8 == 0) o->guest8 = new_interface(ensure_vtable(&g_vt_dsound8, sab_ds_methods_dsound8, sab_ds_methods_dsound8_count), slot_of_object(o));
    if (o->guest8) {
      result = o->guest8;
      o->refs++;
      hr = DS_OK;
    } else {
      hr = DSERR_OUTOFMEMORY;
    }
  }
  ds_unlock();

  if (hr == DS_OK) sab_wr32(ppv, result);
  g_eax = (uint32_t)hr;
}

static void dsound_addref(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  int refs = 0;
  if (o) {
    ds_lock();
    refs = ++o->refs;
    ds_unlock();
  }
  g_eax = (uint32_t)refs;
}

static void dsound_release(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  int refs = 0;
  if (o) {
    ds_lock();
    refs = --o->refs;
    if (refs <= 0) {
      uint32_t slot = slot_of_object(o);
      /* Releasing the device invalidates its buffers on real hardware: stop
       * them so nothing keeps mixing after the game shut the device down. */
      for (uint32_t i = 0; i < DS_MAX_BUFFERS; ++i) {
        if (g_buffers[i].used && g_buffers[i].owner == slot) {
          g_buffers[i].playing = 0;
          g_buffers[i].looping = 0;
          g_buffers[i].pos = 0.0;
        }
      }
      o->used = 0;
      refs = 0;
    }
    ds_unlock();
  }
  g_eax = (uint32_t)refs;
}

/* Builds a buffer for CreateSoundBuffer/DuplicateSoundBuffer. */
static int32_t create_buffer_locked(struct ds_object* o, uint32_t desc_va, uint32_t out_va, uint32_t outer, uint32_t* out_obj) {
  uint32_t size, flags, bytes, wfx, slot, total_bytes;
  struct ds_buf* b;
  int32_t hr;

  if (out_va == 0) return DSERR_INVALIDPARAM;
  if (outer != 0) return DSERR_NOAGGREGATION;
  if (desc_va == 0) return DSERR_INVALIDPARAM;

  size = sab_rd32(desc_va);
  if (size < 20) return DSERR_INVALIDPARAM;
  flags = sab_rd32(desc_va + 4);
  bytes = sab_rd32(desc_va + 8);
  wfx = sab_rd32(desc_va + 16);

  slot = alloc_buffer_slot();
  if (slot == 0) return DSERR_OUTOFMEMORY;
  b = &g_buffers[slot - 1];

  if (flags & DSBCAPS_PRIMARYBUFFER) {
    if (o->primary != 0) return DSERR_INVALIDCALL;
    b->is_primary = 1;
    if (wfx != 0) {
      hr = parse_wfx(wfx, b);
      if (hr != DS_OK) return hr;
    } else {
      b->channels = 2;
      b->bits = 16;
      b->rate = DS_MIX_OUT_RATE;
      b->block_align = 4;
    }
    if (bytes < b->block_align) bytes = DS_PRIMARY_BYTES;
  } else {
    if (wfx == 0) return DSERR_INVALIDPARAM;
    hr = parse_wfx(wfx, b);
    if (hr != DS_OK) return hr;
    if (bytes < DSBSIZE_MIN || bytes > DSBSIZE_MAX) return DSERR_INVALIDPARAM;
  }

  total_bytes = bytes & ~(b->block_align - 1u);
  if (total_bytes < b->block_align) return DSERR_INVALIDPARAM;

  b->data = data_new(total_bytes);
  if (!b->data) return DSERR_OUTOFMEMORY;

  b->caps = flags | DSBCAPS_LOCSOFTWARE;
  b->volume = DSBVOLUME_MAX;
  b->pan = DSBPAN_CENTER;
  b->frequency = DSBFREQUENCY_ORIGINAL;
  b->pos = 0.0;
  b->refs = 1;
  b->owner = slot_of_object(o);
  b->min_dist = DS3D_DEFAULTMINDISTANCE;
  b->max_dist = DS3D_DEFAULTMAXDISTANCE;
  b->cone_volume = DS3D_DEFAULTCONEOUTSIDEVOLUME;
  b->cone_in = 360;
  b->cone_out = 360;
  b->l_front[2] = 1.0f;
  b->l_top[1] = 1.0f;
  b->l_distance = 1.0f;
  b->l_rolloff = 1.0f;
  b->l_doppler = 1.0f;

  b->guest = new_interface(ensure_vtable(&g_vt_buffer, sab_ds_methods_buffer, sab_ds_methods_buffer_count), slot);
  if (b->guest == 0) {
    data_unref(b->data);
    b->data = NULL;
    return DSERR_OUTOFMEMORY;
  }
  b->used = 1;
  if (b->is_primary) o->primary = slot;

  sab_wr32(out_va, b->guest);
  if (out_obj) *out_obj = b->guest;
  return DS_OK;
}

static void dsound_create_buffer(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  int32_t hr;

  if (!o) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  hr = create_buffer_locked(o, ARG(1), ARG(2), ARG(3), NULL);
  ds_unlock();
  g_eax = (uint32_t)hr;
}

static void dsound_get_caps(void) {
  uint32_t va = ARG(1);
  uint32_t flags;

  if (!obj_from_this(ARG(0)) || va == 0 || sab_rd32(va) < sizeof(ds_abi_caps)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  flags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT |
          DSCAPS_CONTINUOUSRATE | DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO |
          DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;

  memset(SAB_G2H(va), 0, sizeof(ds_abi_caps));
  sab_wr32(va + 0, sizeof(ds_abi_caps));
  sab_wr32(va + 4, flags);
  sab_wr32(va + 8, DSBFREQUENCY_MIN);
  sab_wr32(va + 12, DSBFREQUENCY_MAX);
  sab_wr32(va + 16, 1); /* dwPrimaryBuffers */
  sab_wr32(va + 20, 8);
  sab_wr32(va + 24, 8);
  sab_wr32(va + 28, 8);
  sab_wr32(va + 32, 8);
  sab_wr32(va + 36, 8);
  sab_wr32(va + 40, 8);
  g_eax = (uint32_t)DS_OK;
}

static void dsound_duplicate(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  struct ds_buf* src = buf_from_this(ARG(1));
  uint32_t out_va = ARG(2);
  struct ds_buf* b;
  uint32_t slot, obj;

  if (!o || !src || out_va == 0 || src->is_primary) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  ds_lock();
  slot = alloc_buffer_slot();
  if (slot == 0) {
    ds_unlock();
    g_eax = (uint32_t)DSERR_OUTOFMEMORY;
    return;
  }
  b = &g_buffers[slot - 1];
  *b = *src;
  b->guest = 0;
  b->guest3d = 0;
  b->guest_notify = 0;
  b->guest_listener = 0;
  b->notify_count = 0;
  b->playing = 0;
  b->looping = 0;
  b->pos = 0.0;
  b->refs = 1;
  b->owner = slot_of_object(o);
  b->data->refs++;

  obj = new_interface(ensure_vtable(&g_vt_buffer, sab_ds_methods_buffer, sab_ds_methods_buffer_count), slot);
  if (obj == 0) {
    b->data->refs--;
    b->used = 0;
    ds_unlock();
    g_eax = (uint32_t)DSERR_OUTOFMEMORY;
    return;
  }
  b->guest = obj;
  b->used = 1;
  sab_wr32(out_va, obj);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void dsound_set_cooperative_level(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  uint32_t hwnd = ARG(1), level = ARG(2);

  if (!o || level < DSSCL_NORMAL || level > DSSCL_WRITEPRIMARY) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  o->hwnd = hwnd;
  o->level = level;
  ds_unlock();

  open_audio_device();
  g_eax = (uint32_t)DS_OK;
}

static void dsound_compact(void) {
  g_eax = obj_from_this(ARG(0)) ? (uint32_t)DS_OK : (uint32_t)DSERR_INVALIDPARAM;
}

static void dsound_get_speaker_config(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!o || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  sab_wr32(va, o->speaker);
  g_eax = (uint32_t)DS_OK;
}

static void dsound_set_speaker_config(void) {
  struct ds_object* o = obj_from_this(ARG(0));
  if (!o) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  o->speaker = ARG(1);
  g_eax = (uint32_t)DS_OK;
}

static void dsound_verify_certification(void) {
  uint32_t va = ARG(1);
  if (!obj_from_this(ARG(0)) || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  sab_wr32(va, DS_CERTIFIED);
  g_eax = (uint32_t)DS_OK;
}

static void dsound_initialize(void) {
  g_eax = obj_from_this(ARG(0)) ? (uint32_t)DSERR_ALREADYINITIALIZED : (uint32_t)DSERR_INVALIDPARAM;
}

/* ── IDirectSoundBuffer ────────────────────────────────────────────────── */
static void buffer_qi(void) {
  static const uint8_t iid_unknown[16] = DS_IID_UNKNOWN_BYTES;
  static const uint8_t iid_buffer[16] = DS_IID_BUFFER_BYTES;
  static const uint8_t iid_notify[16] = DS_IID_NOTIFY_BYTES;
  static const uint8_t iid_3dbuffer[16] = DS_IID_3DBUFFER_BYTES;
  static const uint8_t iid_3dlistener[16] = DS_IID_3DLISTENER_BYTES;
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t riid = ARG(1), ppv = ARG(2), result = 0, slot;
  int32_t hr = DS_E_NOINTERFACE;
  int addref = 0;

  if (!b || ppv == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  slot = slot_of_buffer(b);

  ds_lock();
  if (iid_is(riid, iid_unknown) || iid_is(riid, iid_buffer)) {
    result = ARG(0);
    addref = 1;
    hr = DS_OK;
  } else if (iid_is(riid, iid_notify)) {
    if (!(b->caps & DSBCAPS_CTRLPOSITIONNOTIFY)) {
      hr = DS_E_NOINTERFACE;
    } else {
      if (b->guest_notify == 0) b->guest_notify = new_interface(ensure_vtable(&g_vt_notify, sab_ds_methods_notify, sab_ds_methods_notify_count), slot);
      result = b->guest_notify;
      addref = result != 0;
      hr = result ? DS_OK : DSERR_OUTOFMEMORY;
    }
  } else if (iid_is(riid, iid_3dbuffer)) {
    if (!(b->caps & DSBCAPS_CTRL3D) || b->is_primary) {
      hr = DS_E_NOINTERFACE;
    } else {
      if (b->guest3d == 0) b->guest3d = new_interface(ensure_vtable(&g_vt_3dbuffer, sab_ds_methods_3dbuffer, sab_ds_methods_3dbuffer_count), slot);
      result = b->guest3d;
      addref = result != 0;
      hr = result ? DS_OK : DSERR_OUTOFMEMORY;
    }
  } else if (iid_is(riid, iid_3dlistener)) {
    if (!b->is_primary) {
      hr = DS_E_NOINTERFACE;
    } else {
      if (b->guest_listener == 0) b->guest_listener = new_interface(ensure_vtable(&g_vt_listener, sab_ds_methods_listener, sab_ds_methods_listener_count), slot);
      result = b->guest_listener;
      addref = result != 0;
      hr = result ? DS_OK : DSERR_OUTOFMEMORY;
    }
  }
  if (addref) b->refs++;
  ds_unlock();

  if (hr == DS_OK) sab_wr32(ppv, result);
  g_eax = (uint32_t)hr;
}

static void buffer_addref(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  int refs = 0;
  if (b) {
    ds_lock();
    refs = ++b->refs;
    ds_unlock();
  }
  g_eax = (uint32_t)refs;
}

static void buffer_release(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  int refs = 0;
  if (b) {
    ds_lock();
    refs = --b->refs;
    if (refs <= 0) {
      buffer_destroy_locked(b);
      refs = 0;
    }
    ds_unlock();
  }
  g_eax = (uint32_t)refs;
}

static void buffer_get_caps(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0 || sab_rd32(va) < sizeof(ds_abi_buffercaps)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va + 0, sizeof(ds_abi_buffercaps));
  sab_wr32(va + 4, b->caps);
  sab_wr32(va + 8, b->data ? b->data->bytes : 0);
  sab_wr32(va + 12, 0);
  sab_wr32(va + 16, 0);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_get_current_position(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t play_va = ARG(1), write_va = ARG(2);
  uint32_t total, total_bytes, play_bytes, write_bytes;
  double pos, lead, play_pos;

  if (!b || (play_va == 0 && write_va == 0)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  ds_lock();
  pump_locked();
  total = buf_frames(b);
  total_bytes = b->data ? b->data->bytes : 0;
  if (total == 0 || total_bytes == 0) {
    play_bytes = write_bytes = 0;
  } else {
    pos = b->pos;
    if (!b->playing) {
      /* A stopped buffer reports both cursors where it stopped. */
      write_bytes = ((uint32_t)pos * b->block_align) % total_bytes;
      play_bytes = write_bytes;
    } else {
      /* The play cursor is where the mixer has consumed up to; the write
       * cursor leads it by the mix-ahead margin, so a streaming game can
       * write at the write cursor without racing the audio thread. */
      lead = DS_WRITE_CURSOR_LEAD * buf_effective_rate(b);
      if (lead > (double)total * 0.5) lead = (double)total * 0.5;
      play_pos = pos;
      play_bytes = ((uint32_t)play_pos * b->block_align) % total_bytes;
      write_bytes = ((uint32_t)(pos + lead) * b->block_align) % total_bytes;
    }
  }
  ds_unlock();

  if (play_va) sab_wr32(play_va, play_bytes);
  if (write_va) sab_wr32(write_va, write_bytes);
  g_eax = (uint32_t)DS_OK;
}

static void buffer_get_format(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  uint32_t allocated = ARG(2), written_va = ARG(3);

  if (!b || va == 0 || allocated < sizeof(ds_abi_wfx)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr16(va + 0, WAVE_FORMAT_PCM);
  sab_wr16(va + 2, b->channels);
  sab_wr32(va + 4, b->rate);
  sab_wr32(va + 8, b->rate * b->block_align);
  sab_wr16(va + 12, (uint16_t)b->block_align);
  sab_wr16(va + 14, b->bits);
  sab_wr16(va + 16, 0);
  ds_unlock();
  if (written_va) sab_wr32(written_va, sizeof(ds_abi_wfx));
  g_eax = (uint32_t)DS_OK;
}

static void buffer_get_volume(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va, (uint32_t)b->volume);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_get_pan(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va, (uint32_t)b->pan);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_get_frequency(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va, b->frequency ? b->frequency : b->rate);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_get_status(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  uint32_t status = 0;

  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  pump_locked();
  if (b->playing) {
    status |= DSBSTATUS_PLAYING | DSBSTATUS_LOCSOFTWARE;
    if (b->looping) status |= DSBSTATUS_LOOPING;
  }
  ds_unlock();
  sab_wr32(va, status);
  g_eax = (uint32_t)DS_OK;
}

static void buffer_initialize(void) {
  g_eax = buf_from_this(ARG(0)) ? (uint32_t)DSERR_ALREADYINITIALIZED : (uint32_t)DSERR_INVALIDPARAM;
}

static void buffer_lock(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t offset = ARG(1), bytes = ARG(2);
  uint32_t pp1 = ARG(3), pb1 = ARG(4), pp2 = ARG(5), pb2 = ARG(6), flags = ARG(7);
  uint32_t total, first, second, base;

  if (!b || b->data == NULL || pp1 == 0 || pb1 == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (flags & ~(DSBLOCK_FROMWRITECURSOR | DSBLOCK_ENTIREBUFFER)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  ds_lock();
  pump_locked();
  total = b->data->bytes;
  base = b->data->va;

  if (flags & DSBLOCK_ENTIREBUFFER) {
    offset = 0;
    bytes = total;
  } else if (flags & DSBLOCK_FROMWRITECURSOR) {
    uint32_t frames = buf_frames(b);
    if (frames != 0) {
      double write_pos = b->pos;
      if (b->playing) {
        double lead = DS_WRITE_CURSOR_LEAD * buf_effective_rate(b);
        if (lead > (double)frames * 0.5) lead = (double)frames * 0.5;
        write_pos += lead;
      }
      offset = ((uint32_t)write_pos * b->block_align) % (frames * b->block_align);
    } else {
      offset = 0;
    }
    if (bytes == 0) bytes = total - offset;
  }

  if (offset >= total || bytes == 0 || bytes > total) {
    ds_unlock();
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  if (offset + bytes <= total) {
    first = bytes;
    second = 0;
  } else {
    first = total - offset;
    second = bytes - first;
  }
  ds_unlock();

  sab_wr32(pp1, base + offset);
  sab_wr32(pb1, first);
  if (pp2) sab_wr32(pp2, second ? base : 0);
  if (pb2) sab_wr32(pb2, second);
  g_eax = (uint32_t)DS_OK;
}

static void buffer_play(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t reserved1 = ARG(1), flags = ARG(3);
  int need_device = 0;

  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (reserved1 != 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  ds_lock();
  if (b->is_primary) {
    /* The primary is always "playing" in DirectSound; its contents are only
     * audible in DSSCL_WRITEPRIMARY, where the game writes the mix itself.
     * Gaming titles of this era call Play(0, 0, DSBPLAY_LOOPING) on the
     * primary during initialisation and check the result, so report success
     * instead of DSERR_PRIOLEVELNEEDED and leave the primary unplayed. */
    struct ds_object* o = (b->owner && b->owner <= DS_MAX_OBJECTS && g_objects[b->owner - 1].used) ? &g_objects[b->owner - 1] : NULL;
    if (!o || o->level != DSSCL_WRITEPRIMARY) {
      ds_unlock();
      g_eax = (uint32_t)DS_OK;
      return;
    }
  }
  if (!b->playing) {
    b->playing = 1;
    need_device = 1;
  }
  b->looping = (flags & DSBPLAY_LOOPING) ? 1 : 0;
  ds_unlock();

  if (need_device) open_audio_device();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_set_current_position(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t offset = ARG(1);
  uint32_t total;

  if (!b || b->data == NULL) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  total = b->data->bytes;
  if (offset >= total) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->pos = (double)(offset / (b->block_align ? b->block_align : 1u));
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_set_format(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  uint32_t total;

  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  {
    struct ds_buf tmp = *b;
    int32_t hr = parse_wfx(va, &tmp);
    if (hr != DS_OK) {
      ds_unlock();
      g_eax = (uint32_t)hr;
      return;
    }
    b->channels = tmp.channels;
    b->bits = tmp.bits;
    b->rate = tmp.rate;
    b->block_align = tmp.block_align;
  }
  total = buf_frames(b);
  if (b->pos >= (double)total) {
    b->playing = 0;
    b->looping = 0;
    b->pos = 0.0;
  }
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_set_volume(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  int32_t volume = (int32_t)ARG(1);

  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (!b->is_primary && !(b->caps & DSBCAPS_CTRLVOLUME)) {
    g_eax = (uint32_t)DSERR_CONTROLUNAVAIL;
    return;
  }
  if (volume > DSBVOLUME_MAX) volume = DSBVOLUME_MAX;
  if (volume < DSBVOLUME_MIN) volume = DSBVOLUME_MIN;
  ds_lock();
  b->volume = volume;
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_set_pan(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  int32_t pan = (int32_t)ARG(1);

  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (b->is_primary) {
    g_eax = (uint32_t)DSERR_INVALIDCALL;
    return;
  }
  if (!(b->caps & DSBCAPS_CTRLPAN)) {
    g_eax = (uint32_t)DSERR_CONTROLUNAVAIL;
    return;
  }
  if (pan < DSBPAN_LEFT) pan = DSBPAN_LEFT;
  if (pan > DSBPAN_RIGHT) pan = DSBPAN_RIGHT;
  ds_lock();
  b->pan = pan;
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_set_frequency(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t frequency = ARG(1);

  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (frequency != DSBFREQUENCY_ORIGINAL) {
    if (!(b->caps & DSBCAPS_CTRLFREQUENCY)) {
      g_eax = (uint32_t)DSERR_CONTROLUNAVAIL;
      return;
    }
    if (frequency < DSBFREQUENCY_MIN || frequency > DSBFREQUENCY_MAX) {
      g_eax = (uint32_t)DSERR_INVALIDPARAM;
      return;
    }
  }
  ds_lock();
  b->frequency = frequency;
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_stop(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  pump_locked();
  b->playing = 0;
  b->looping = 0;
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer_unlock(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t p1 = ARG(1), n1 = ARG(2), p2 = ARG(3), n2 = ARG(4);
  uint32_t lo = b && b->data ? b->data->va : 0;
  uint32_t hi = b && b->data ? b->data->va + b->data->bytes : 0;

  if (!b || b->data == NULL) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (p1 != 0 && (p1 < lo || p1 >= hi || n1 > hi - p1)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (p2 != 0 && (p2 < lo || p2 >= hi || n2 > hi - p2)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  g_eax = (uint32_t)DS_OK;
}

static void buffer_restore(void) {
  g_eax = buf_from_this(ARG(0)) ? (uint32_t)DS_OK : (uint32_t)DSERR_INVALIDPARAM;
}

/* ── IDirectSoundNotify ────────────────────────────────────────────────── */
static void notify_set_positions(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t count = ARG(1), positions = ARG(2);

  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  if (count > DSBNOTIFICATIONS_MAX || (count != 0 && positions == 0)) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }

  ds_lock();
  b->notify_count = count < DS_MAX_NOTIFY ? count : DS_MAX_NOTIFY;
  for (uint32_t i = 0; i < b->notify_count; ++i) {
    b->notify_offset[i] = sab_rd32(positions + 8 * i);
    b->notify_event[i] = sab_rd32(positions + 8 * i + 4);
  }
  ds_unlock();

  if (count != 0) {
    /* Events are kernel32 handles the audio thread cannot see. Record the
     * request so the game proceeds, but never signal it. */
    sab_unimplemented("IDirectSoundNotify::SetNotificationPositions event signalling");
  }
  g_eax = (uint32_t)DS_OK;
}

/* ── IDirectSound3DBuffer ──────────────────────────────────────────────── */
static void buffer3d_get_all(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va + 0, sizeof(ds_abi_3dbuffer));
  wr_f32(va + 4, b->p3[0]);
  wr_f32(va + 8, b->p3[1]);
  wr_f32(va + 12, b->p3[2]);
  wr_f32(va + 16, b->v3[0]);
  wr_f32(va + 20, b->v3[1]);
  wr_f32(va + 24, b->v3[2]);
  sab_wr32(va + 28, b->cone_in);
  sab_wr32(va + 32, b->cone_out);
  wr_f32(va + 36, b->cone[0]);
  wr_f32(va + 40, b->cone[1]);
  wr_f32(va + 44, b->cone[2]);
  sab_wr32(va + 48, (uint32_t)b->cone_volume);
  wr_f32(va + 52, b->min_dist);
  wr_f32(va + 56, b->max_dist);
  sab_wr32(va + 60, b->mode3d);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_cone_angles(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t in_va = ARG(1), out_va = ARG(2);
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  if (in_va) sab_wr32(in_va, b->cone_in);
  if (out_va) sab_wr32(out_va, b->cone_out);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_cone_orientation(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va + 0, b->cone[0]);
  wr_f32(va + 4, b->cone[1]);
  wr_f32(va + 8, b->cone[2]);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_cone_volume(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va, (uint32_t)b->cone_volume);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_max_distance(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va, b->max_dist);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_min_distance(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va, b->min_dist);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_mode(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va, b->mode3d);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_position(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va + 0, b->p3[0]);
  wr_f32(va + 4, b->p3[1]);
  wr_f32(va + 8, b->p3[2]);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_get_velocity(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va + 0, b->v3[0]);
  wr_f32(va + 4, b->v3[1]);
  wr_f32(va + 8, b->v3[2]);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_all(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->p3[0] = rd_f32(va + 4);
  b->p3[1] = rd_f32(va + 8);
  b->p3[2] = rd_f32(va + 12);
  b->v3[0] = rd_f32(va + 16);
  b->v3[1] = rd_f32(va + 20);
  b->v3[2] = rd_f32(va + 24);
  b->cone_in = sab_rd32(va + 28);
  b->cone_out = sab_rd32(va + 32);
  b->cone[0] = rd_f32(va + 36);
  b->cone[1] = rd_f32(va + 40);
  b->cone[2] = rd_f32(va + 44);
  b->cone_volume = (int32_t)sab_rd32(va + 48);
  b->min_dist = rd_f32(va + 52);
  b->max_dist = rd_f32(va + 56);
  b->mode3d = sab_rd32(va + 60);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_cone_angles(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->cone_in = ARG(1);
  b->cone_out = ARG(2);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_cone_orientation(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->cone[0] = rd_f32(g_esp + 4u * 1u);
  b->cone[1] = rd_f32(g_esp + 4u * 2u);
  b->cone[2] = rd_f32(g_esp + 4u * 3u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_cone_volume(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->cone_volume = (int32_t)ARG(1);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_max_distance(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->max_dist = rd_f32(g_esp + 4u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_min_distance(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->min_dist = rd_f32(g_esp + 4u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_mode(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->mode3d = ARG(1);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_position(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->p3[0] = rd_f32(g_esp + 4u * 1u);
  b->p3[1] = rd_f32(g_esp + 4u * 2u);
  b->p3[2] = rd_f32(g_esp + 4u * 3u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void buffer3d_set_velocity(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->v3[0] = rd_f32(g_esp + 4u * 1u);
  b->v3[1] = rd_f32(g_esp + 4u * 2u);
  b->v3[2] = rd_f32(g_esp + 4u * 3u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

/* ── IDirectSound3DListener ────────────────────────────────────────────── */
static void listener_get_all(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  sab_wr32(va + 0, sizeof(ds_abi_3dlistener));
  wr_f32(va + 4, b->l_pos[0]);
  wr_f32(va + 8, b->l_pos[1]);
  wr_f32(va + 12, b->l_pos[2]);
  wr_f32(va + 16, b->l_vel[0]);
  wr_f32(va + 20, b->l_vel[1]);
  wr_f32(va + 24, b->l_vel[2]);
  wr_f32(va + 28, b->l_front[0]);
  wr_f32(va + 32, b->l_front[1]);
  wr_f32(va + 36, b->l_front[2]);
  wr_f32(va + 40, b->l_top[0]);
  wr_f32(va + 44, b->l_top[1]);
  wr_f32(va + 48, b->l_top[2]);
  wr_f32(va + 52, b->l_distance);
  wr_f32(va + 56, b->l_rolloff);
  wr_f32(va + 60, b->l_doppler);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_get_distance_factor(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va, b->l_distance);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_get_doppler_factor(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va, b->l_doppler);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_get_orientation(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t front = ARG(1), top = ARG(2);
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  if (front) {
    wr_f32(front + 0, b->l_front[0]);
    wr_f32(front + 4, b->l_front[1]);
    wr_f32(front + 8, b->l_front[2]);
  }
  if (top) {
    wr_f32(top + 0, b->l_top[0]);
    wr_f32(top + 4, b->l_top[1]);
    wr_f32(top + 8, b->l_top[2]);
  }
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_get_position(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va + 0, b->l_pos[0]);
  wr_f32(va + 4, b->l_pos[1]);
  wr_f32(va + 8, b->l_pos[2]);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_get_rolloff_factor(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va, b->l_rolloff);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_get_velocity(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  wr_f32(va + 0, b->l_vel[0]);
  wr_f32(va + 4, b->l_vel[1]);
  wr_f32(va + 8, b->l_vel[2]);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_all(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  uint32_t va = ARG(1);
  if (!b || va == 0) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_pos[0] = rd_f32(va + 4);
  b->l_pos[1] = rd_f32(va + 8);
  b->l_pos[2] = rd_f32(va + 12);
  b->l_vel[0] = rd_f32(va + 16);
  b->l_vel[1] = rd_f32(va + 20);
  b->l_vel[2] = rd_f32(va + 24);
  b->l_front[0] = rd_f32(va + 28);
  b->l_front[1] = rd_f32(va + 32);
  b->l_front[2] = rd_f32(va + 36);
  b->l_top[0] = rd_f32(va + 40);
  b->l_top[1] = rd_f32(va + 44);
  b->l_top[2] = rd_f32(va + 48);
  b->l_distance = rd_f32(va + 52);
  b->l_rolloff = rd_f32(va + 56);
  b->l_doppler = rd_f32(va + 60);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_distance_factor(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_distance = rd_f32(g_esp + 4u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_doppler_factor(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_doppler = rd_f32(g_esp + 4u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_orientation(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_front[0] = rd_f32(g_esp + 4u * 1u);
  b->l_front[1] = rd_f32(g_esp + 4u * 2u);
  b->l_front[2] = rd_f32(g_esp + 4u * 3u);
  b->l_top[0] = rd_f32(g_esp + 4u * 4u);
  b->l_top[1] = rd_f32(g_esp + 4u * 5u);
  b->l_top[2] = rd_f32(g_esp + 4u * 6u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_position(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_pos[0] = rd_f32(g_esp + 4u * 1u);
  b->l_pos[1] = rd_f32(g_esp + 4u * 2u);
  b->l_pos[2] = rd_f32(g_esp + 4u * 3u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_rolloff_factor(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_rolloff = rd_f32(g_esp + 4u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_set_velocity(void) {
  struct ds_buf* b = buf_from_this(ARG(0));
  if (!b) {
    g_eax = (uint32_t)DSERR_INVALIDPARAM;
    return;
  }
  ds_lock();
  b->l_vel[0] = rd_f32(g_esp + 4u * 1u);
  b->l_vel[1] = rd_f32(g_esp + 4u * 2u);
  b->l_vel[2] = rd_f32(g_esp + 4u * 3u);
  ds_unlock();
  g_eax = (uint32_t)DS_OK;
}

static void listener_commit(void) {
  g_eax = buf_from_this(ARG(0)) ? (uint32_t)DS_OK : (uint32_t)DSERR_INVALIDPARAM;
}

/* ── Entry points and registration ─────────────────────────────────────── */
const struct sab_com_method sab_ds_methods_dsound[] = {
    {"IDirectSound::QueryInterface", dsound_qi, 12},
    {"IDirectSound::AddRef", dsound_addref, 4},
    {"IDirectSound::Release", dsound_release, 4},
    {"IDirectSound::CreateSoundBuffer", dsound_create_buffer, 16},
    {"IDirectSound::GetCaps", dsound_get_caps, 8},
    {"IDirectSound::DuplicateSoundBuffer", dsound_duplicate, 12},
    {"IDirectSound::SetCooperativeLevel", dsound_set_cooperative_level, 12},
    {"IDirectSound::Compact", dsound_compact, 4},
    {"IDirectSound::GetSpeakerConfig", dsound_get_speaker_config, 8},
    {"IDirectSound::SetSpeakerConfig", dsound_set_speaker_config, 8},
    {"IDirectSound::Initialize", dsound_initialize, 8},
};
const size_t sab_ds_methods_dsound_count = sizeof sab_ds_methods_dsound / sizeof sab_ds_methods_dsound[0];

const struct sab_com_method sab_ds_methods_dsound8[] = {
    {"IDirectSound8::QueryInterface", dsound_qi, 12},
    {"IDirectSound8::AddRef", dsound_addref, 4},
    {"IDirectSound8::Release", dsound_release, 4},
    {"IDirectSound8::CreateSoundBuffer", dsound_create_buffer, 16},
    {"IDirectSound8::GetCaps", dsound_get_caps, 8},
    {"IDirectSound8::DuplicateSoundBuffer", dsound_duplicate, 12},
    {"IDirectSound8::SetCooperativeLevel", dsound_set_cooperative_level, 12},
    {"IDirectSound8::Compact", dsound_compact, 4},
    {"IDirectSound8::GetSpeakerConfig", dsound_get_speaker_config, 8},
    {"IDirectSound8::SetSpeakerConfig", dsound_set_speaker_config, 8},
    {"IDirectSound8::Initialize", dsound_initialize, 8},
    {"IDirectSound8::VerifyCertification", dsound_verify_certification, 8},
};
const size_t sab_ds_methods_dsound8_count = sizeof sab_ds_methods_dsound8 / sizeof sab_ds_methods_dsound8[0];

const struct sab_com_method sab_ds_methods_buffer[] = {
    {"IDirectSoundBuffer::QueryInterface", buffer_qi, 12},
    {"IDirectSoundBuffer::AddRef", buffer_addref, 4},
    {"IDirectSoundBuffer::Release", buffer_release, 4},
    {"IDirectSoundBuffer::GetCaps", buffer_get_caps, 8},
    {"IDirectSoundBuffer::GetCurrentPosition", buffer_get_current_position, 12},
    {"IDirectSoundBuffer::GetFormat", buffer_get_format, 16},
    {"IDirectSoundBuffer::GetVolume", buffer_get_volume, 8},
    {"IDirectSoundBuffer::GetPan", buffer_get_pan, 8},
    {"IDirectSoundBuffer::GetFrequency", buffer_get_frequency, 8},
    {"IDirectSoundBuffer::GetStatus", buffer_get_status, 8},
    {"IDirectSoundBuffer::Initialize", buffer_initialize, 12},
    {"IDirectSoundBuffer::Lock", buffer_lock, 32},
    {"IDirectSoundBuffer::Play", buffer_play, 16},
    {"IDirectSoundBuffer::SetCurrentPosition", buffer_set_current_position, 8},
    {"IDirectSoundBuffer::SetFormat", buffer_set_format, 8},
    {"IDirectSoundBuffer::SetVolume", buffer_set_volume, 8},
    {"IDirectSoundBuffer::SetPan", buffer_set_pan, 8},
    {"IDirectSoundBuffer::SetFrequency", buffer_set_frequency, 8},
    {"IDirectSoundBuffer::Stop", buffer_stop, 4},
    {"IDirectSoundBuffer::Unlock", buffer_unlock, 20},
    {"IDirectSoundBuffer::Restore", buffer_restore, 4},
};
const size_t sab_ds_methods_buffer_count = sizeof sab_ds_methods_buffer / sizeof sab_ds_methods_buffer[0];

const struct sab_com_method sab_ds_methods_3dbuffer[] = {
    {"IDirectSound3DBuffer::QueryInterface", buffer_qi, 12},
    {"IDirectSound3DBuffer::AddRef", buffer_addref, 4},
    {"IDirectSound3DBuffer::Release", buffer_release, 4},
    {"IDirectSound3DBuffer::GetAllParameters", buffer3d_get_all, 8},
    {"IDirectSound3DBuffer::GetConeAngles", buffer3d_get_cone_angles, 12},
    {"IDirectSound3DBuffer::GetConeOrientation", buffer3d_get_cone_orientation, 8},
    {"IDirectSound3DBuffer::GetConeOutsideVolume", buffer3d_get_cone_volume, 8},
    {"IDirectSound3DBuffer::GetMaxDistance", buffer3d_get_max_distance, 8},
    {"IDirectSound3DBuffer::GetMinDistance", buffer3d_get_min_distance, 8},
    {"IDirectSound3DBuffer::GetMode", buffer3d_get_mode, 8},
    {"IDirectSound3DBuffer::GetPosition", buffer3d_get_position, 8},
    {"IDirectSound3DBuffer::GetVelocity", buffer3d_get_velocity, 8},
    {"IDirectSound3DBuffer::SetAllParameters", buffer3d_set_all, 12},
    {"IDirectSound3DBuffer::SetConeAngles", buffer3d_set_cone_angles, 16},
    {"IDirectSound3DBuffer::SetConeOrientation", buffer3d_set_cone_orientation, 20},
    {"IDirectSound3DBuffer::SetConeOutsideVolume", buffer3d_set_cone_volume, 12},
    {"IDirectSound3DBuffer::SetMaxDistance", buffer3d_set_max_distance, 12},
    {"IDirectSound3DBuffer::SetMinDistance", buffer3d_set_min_distance, 12},
    {"IDirectSound3DBuffer::SetMode", buffer3d_set_mode, 12},
    {"IDirectSound3DBuffer::SetPosition", buffer3d_set_position, 20},
    {"IDirectSound3DBuffer::SetVelocity", buffer3d_set_velocity, 20},
};
const size_t sab_ds_methods_3dbuffer_count = sizeof sab_ds_methods_3dbuffer / sizeof sab_ds_methods_3dbuffer[0];

const struct sab_com_method sab_ds_methods_listener[] = {
    {"IDirectSound3DListener::QueryInterface", buffer_qi, 12},
    {"IDirectSound3DListener::AddRef", buffer_addref, 4},
    {"IDirectSound3DListener::Release", buffer_release, 4},
    {"IDirectSound3DListener::GetAllParameters", listener_get_all, 8},
    {"IDirectSound3DListener::GetDistanceFactor", listener_get_distance_factor, 8},
    {"IDirectSound3DListener::GetDopplerFactor", listener_get_doppler_factor, 8},
    {"IDirectSound3DListener::GetOrientation", listener_get_orientation, 12},
    {"IDirectSound3DListener::GetPosition", listener_get_position, 8},
    {"IDirectSound3DListener::GetRolloffFactor", listener_get_rolloff_factor, 8},
    {"IDirectSound3DListener::GetVelocity", listener_get_velocity, 8},
    {"IDirectSound3DListener::SetAllParameters", listener_set_all, 12},
    {"IDirectSound3DListener::SetDistanceFactor", listener_set_distance_factor, 12},
    {"IDirectSound3DListener::SetDopplerFactor", listener_set_doppler_factor, 12},
    {"IDirectSound3DListener::SetOrientation", listener_set_orientation, 32},
    {"IDirectSound3DListener::SetPosition", listener_set_position, 20},
    {"IDirectSound3DListener::SetRolloffFactor", listener_set_rolloff_factor, 12},
    {"IDirectSound3DListener::SetVelocity", listener_set_velocity, 20},
    {"IDirectSound3DListener::CommitDeferredSettings", listener_commit, 4},
};
const size_t sab_ds_methods_listener_count = sizeof sab_ds_methods_listener / sizeof sab_ds_methods_listener[0];

const struct sab_com_method sab_ds_methods_notify[] = {
    {"IDirectSoundNotify::QueryInterface", buffer_qi, 12},
    {"IDirectSoundNotify::AddRef", buffer_addref, 4},
    {"IDirectSoundNotify::Release", buffer_release, 4},
    {"IDirectSoundNotify::SetNotificationPositions", notify_set_positions, 12},
};
const size_t sab_ds_methods_notify_count = sizeof sab_ds_methods_notify / sizeof sab_ds_methods_notify[0];

static int32_t direct_sound_create(uint32_t guid, uint32_t out_va, uint32_t outer) {
  struct ds_object* o;
  uint32_t slot, obj, vtable;

  (void)guid; /* the default device is the only one we expose */
  if (out_va == 0) return DSERR_INVALIDPARAM;
  if (outer != 0) return DSERR_NOAGGREGATION;

  ds_lock();
  vtable = ensure_vtable(&g_vt_dsound, sab_ds_methods_dsound, sab_ds_methods_dsound_count);
  slot = vtable ? alloc_object_slot() : 0;
  if (slot == 0) {
    ds_unlock();
    return DSERR_OUTOFMEMORY;
  }
  obj = new_interface(vtable, slot);
  if (obj == 0) {
    g_objects[slot - 1].used = 0;
    ds_unlock();
    return DSERR_OUTOFMEMORY;
  }
  o = &g_objects[slot - 1];
  o->guest = obj;
  o->refs = 1;
  ds_unlock();

  sab_wr32(out_va, obj);
  return DS_OK;
}

static void export_direct_sound_create(void) {
  g_eax = (uint32_t)direct_sound_create(ARG(0), ARG(1), ARG(2));
}

static const struct sab_export dsound_exports[] = {
    {"DSOUND.DLL", NULL, 1, export_direct_sound_create, 12},
    {"DSOUND.DLL", "DirectSoundCreate", 0, export_direct_sound_create, 12},
};

void sab_register_dsound(void) {
  if (g_lock == NULL) g_lock = SDL_CreateMutex();
  g_no_device = getenv("SAB_DSOUND_NODEVICE") != NULL; /* test hook: force the timer path */
  g_last_ns = now_ns();
  g_last_callback_ns = g_last_ns;
  sab_register_exports(dsound_exports, sizeof dsound_exports / sizeof dsound_exports[0]);
}
