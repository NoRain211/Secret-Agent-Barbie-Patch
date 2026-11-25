/* End-to-end DirectSound COM flow through the guest bridges:
 *
 *   DirectSoundCreate -> SetCooperativeLevel -> primary SetFormat ->
 *   CreateSoundBuffer -> Lock/Unlock (including wraparound) -> Play ->
 *   GetStatus/GetCurrentPosition advancing in real time -> Duplicate ->
 *   QueryInterface (notify / 3D buffer / listener).
 *
 * Run with "device" (SDL dummy audio driver) or "nodevice"
 * (SAB_DSOUND_NODEVICE=1, cursors advance from the clock).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "dsound_abi.h"
#include "sab/testsupport.h"

static uint32_t g_ds;

static uint32_t alloc_bytes(uint32_t n) {
  uint32_t va = sab_guest_alloc(n, 16);
  SAB_CHECK(va != 0);
  memset(SAB_G2H(va), 0, n);
  return va;
}

static uint32_t f2u(float f) {
  uint32_t v;
  memcpy(&v, &f, sizeof v);
  return v;
}

static float u2f(uint32_t v) {
  float f;
  memcpy(&f, &v, sizeof f);
  return f;
}

#define com(...) sab_test_com_call(__VA_ARGS__)

static uint32_t make_iid(const uint8_t id[16]) {
  uint32_t va = alloc_bytes(16);
  memcpy(SAB_G2H(va), id, 16);
  return va;
}

static uint32_t make_wfx(uint16_t channels, uint32_t rate, uint16_t bits) {
  uint32_t va = alloc_bytes(sizeof(ds_abi_wfx));
  sab_wr16(va + 0, WAVE_FORMAT_PCM);
  sab_wr16(va + 2, channels);
  sab_wr32(va + 4, rate);
  sab_wr32(va + 8, rate * (uint32_t)channels * (uint32_t)(bits / 8));
  sab_wr16(va + 12, (uint16_t)(channels * (bits / 8)));
  sab_wr16(va + 14, bits);
  sab_wr16(va + 16, 0);
  return va;
}

static uint32_t make_desc(uint32_t flags, uint32_t bytes, uint32_t wfx) {
  uint32_t va = alloc_bytes(sizeof(ds_abi_bufferdesc));
  sab_wr32(va + 0, sizeof(ds_abi_bufferdesc));
  sab_wr32(va + 4, flags);
  sab_wr32(va + 8, bytes);
  sab_wr32(va + 12, 0);
  sab_wr32(va + 16, wfx);
  return va;
}

static uint32_t create_buffer(uint32_t desc) {
  uint32_t out = alloc_bytes(4);
  SAB_CHECK(com(g_ds, 3, 3, desc, out, 0) == DS_OK);
  SAB_CHECK(sab_rd32(out) != 0);
  return sab_rd32(out);
}

static void test_create(void) {
  static const uint8_t iid_unknown[16] = DS_IID_UNKNOWN_BYTES;
  static const uint8_t iid_dsound[16] = DS_IID_DSOUND_BYTES;
  static const uint8_t iid_bogus[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  uint32_t create_va, out, obj_out;

  create_va = sab_lookup_export("DSOUND.DLL", NULL, 1);
  SAB_CHECK(create_va != 0);
  SAB_CHECK(sab_lookup_export("DSOUND.DLL", "DirectSoundCreate", 0) != 0);

  SAB_CHECK(sab_test_call(create_va, 3, 0, 0, 0) == (uint32_t)DSERR_INVALIDPARAM);
  out = alloc_bytes(4);
  SAB_CHECK(sab_test_call(create_va, 3, 0, out, 0x1234) == (uint32_t)DSERR_NOAGGREGATION);
  SAB_CHECK(sab_test_call(create_va, 3, 0, out, 0) == DS_OK);
  g_ds = sab_rd32(out);
  SAB_CHECK(g_ds != 0);
  SAB_CHECK(sab_rd32(sab_rd32(g_ds)) >= 0xFE000000u); /* vtable holds synthetic VAs */

  /* Identity QueryInterface + refcounts. */
  obj_out = alloc_bytes(4);
  SAB_CHECK(com(g_ds, 0, 2, make_iid(iid_unknown), obj_out) == DS_OK);
  SAB_CHECK(sab_rd32(obj_out) == g_ds);
  SAB_CHECK(com(g_ds, 1, 0) == 3);
  SAB_CHECK(com(g_ds, 2, 0) == 2);

  sab_wr32(obj_out, 0xDEADBEEF);
  SAB_CHECK(com(g_ds, 0, 2, make_iid(iid_dsound), obj_out) == DS_OK);
  SAB_CHECK(sab_rd32(obj_out) == g_ds);
  SAB_CHECK(com(g_ds, 2, 0) == 2);

  sab_wr32(obj_out, 0xDEADBEEF);
  SAB_CHECK(com(g_ds, 0, 2, make_iid(iid_bogus), obj_out) == (uint32_t)DS_E_NOINTERFACE);
  SAB_CHECK(sab_rd32(obj_out) == 0xDEADBEEF); /* untouched on failure */
  SAB_CHECK(com(g_ds, 2, 0) == 1);
}

static void test_caps_and_level(void) {
  uint32_t caps = alloc_bytes(sizeof(ds_abi_caps));
  uint32_t speaker = alloc_bytes(4);

  sab_wr32(caps, sizeof(ds_abi_caps));

  SAB_CHECK(com(g_ds, 4, 1, caps) == DS_OK);
  SAB_CHECK(sab_rd32(caps + 0) == 96);
  SAB_CHECK(sab_rd32(caps + 4) & (DSCAPS_PRIMARYSTEREO | DSCAPS_SECONDARY16BIT | DSCAPS_CONTINUOUSRATE));
  SAB_CHECK(sab_rd32(caps + 8) <= 22050); /* min rate */
  SAB_CHECK(sab_rd32(caps + 12) >= 44100);
  SAB_CHECK(sab_rd32(caps + 16) == 1); /* dwPrimaryBuffers */

  SAB_CHECK(com(g_ds, 8, 1, speaker) == DS_OK);
  SAB_CHECK(sab_rd32(speaker) != 0);
  SAB_CHECK(com(g_ds, 9, 1, DSSPEAKER_COMBINED(DSSPEAKER_HEADPHONE, DSSPEAKER_GEOMETRY_NARROW)) == DS_OK);
  SAB_CHECK(com(g_ds, 8, 1, speaker) == DS_OK);
  SAB_CHECK(sab_rd32(speaker) == DSSPEAKER_COMBINED(DSSPEAKER_HEADPHONE, DSSPEAKER_GEOMETRY_NARROW));
  SAB_CHECK(com(g_ds, 9, 1, DSSPEAKER_COMBINED(DSSPEAKER_STEREO, DSSPEAKER_GEOMETRY_WIDE)) == DS_OK);

  SAB_CHECK(com(g_ds, 7, 0) == DS_OK);       /* Compact */
  SAB_CHECK(com(g_ds, 10, 1, 0) == (uint32_t)DSERR_ALREADYINITIALIZED);

  SAB_CHECK(com(g_ds, 6, 2, 0, 99) == (uint32_t)DSERR_INVALIDPARAM);
  SAB_CHECK(com(g_ds, 6, 2, 0x00012345, DSSCL_PRIORITY) == DS_OK);
}

static uint32_t g_primary;

static void test_primary_format(void) {
  uint32_t caps, wfx_in, wfx_out, written;

  g_primary = create_buffer(make_desc(DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRLVOLUME | DSBCAPS_CTRL3D, 0, 0));

  caps = alloc_bytes(sizeof(ds_abi_buffercaps));
  sab_wr32(caps, sizeof(ds_abi_buffercaps));
  SAB_CHECK(com(g_primary, 3, 1, caps) == DS_OK);
  SAB_CHECK(sab_rd32(caps + 4) & DSBCAPS_PRIMARYBUFFER);

  wfx_in = make_wfx(2, 22050, 16);
  SAB_CHECK(com(g_primary, 14, 1, wfx_in) == DS_OK);

  wfx_out = alloc_bytes(sizeof(ds_abi_wfx));
  written = alloc_bytes(4);
  SAB_CHECK(com(g_primary, 5, 3, wfx_out, 18, written) == DS_OK);
  SAB_CHECK(sab_rd16(wfx_out + 0) == WAVE_FORMAT_PCM);
  SAB_CHECK(sab_rd16(wfx_out + 2) == 2);
  SAB_CHECK(sab_rd32(wfx_out + 4) == 22050);
  SAB_CHECK(sab_rd32(wfx_out + 8) == 22050u * 4u);
  SAB_CHECK(sab_rd16(wfx_out + 12) == 4);
  SAB_CHECK(sab_rd16(wfx_out + 14) == 16);
  SAB_CHECK(sab_rd32(written) == 18);

  /* A buffer smaller than the structure is rejected. */
  SAB_CHECK(com(g_primary, 5, 3, wfx_out, 4, 0) == (uint32_t)DSERR_INVALIDPARAM);

  /* Play on the primary succeeds (the primary is implicitly always playing
   * in DirectSound) but does not make its silence audible. */
  SAB_CHECK(com(g_primary, 12, 3, 0, 0, DSBPLAY_LOOPING) == DS_OK);
  SAB_CHECK(com(g_primary, 18, 0) == DS_OK);

  /* Only one primary buffer per device. */
  {
    uint32_t out = alloc_bytes(4);
    SAB_CHECK(com(g_ds, 3, 3, make_desc(DSBCAPS_PRIMARYBUFFER, 0, 0), out, 0) == (uint32_t)DSERR_INVALIDCALL);
  }
}

static void test_lock_unlock(void) {
  uint32_t desc = make_desc(DSBCAPS_STATIC | DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY |
                                DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_CTRL3D,
                            88200, make_wfx(2, 22050, 16));
  uint32_t buf = create_buffer(desc);
  uint32_t p1 = alloc_bytes(4), n1 = alloc_bytes(4), p2 = alloc_bytes(4), n2 = alloc_bytes(4);
  uint32_t base;

  /* Entire buffer: one region, second empty. */
  SAB_CHECK(com(buf, 11, 7, 0, 0, p1, n1, p2, n2, DSBLOCK_ENTIREBUFFER) == DS_OK);
  SAB_CHECK(sab_rd32(n1) == 88200);
  SAB_CHECK(sab_rd32(n2) == 0);
  SAB_CHECK(sab_rd32(p2) == 0);
  base = sab_rd32(p1);
  SAB_CHECK(base != 0);
  memset(SAB_G2H(base), 0x5A, 16);
  SAB_CHECK(g_mem[base + 15] == 0x5A);
  SAB_CHECK(com(buf, 19, 4, base, 88200, 0, 0) == DS_OK);

  /* Wraparound: 4000 + 200 = 4200, 96 bytes before the end and 104 at the
   * start. */
  SAB_CHECK(com(buf, 11, 7, 88000, 200, p1, n1, p2, n2, 0) == DS_OK);
  SAB_CHECK(sab_rd32(n1) == 200);
  SAB_CHECK(sab_rd32(n2) == 0);
  SAB_CHECK(sab_rd32(p1) == base + 88000);

  SAB_CHECK(com(buf, 11, 7, 88100, 200, p1, n1, p2, n2, 0) == DS_OK);
  SAB_CHECK(sab_rd32(n1) == 100);
  SAB_CHECK(sab_rd32(n2) == 100);
  SAB_CHECK(sab_rd32(p1) == base + 88100);
  SAB_CHECK(sab_rd32(p2) == base);
  SAB_CHECK(com(buf, 19, 4, sab_rd32(p1), 100, sab_rd32(p2), 100) == DS_OK);

  /* Bad requests. */
  SAB_CHECK(com(buf, 11, 7, 88200, 4, p1, n1, p2, n2, 0) == (uint32_t)DSERR_INVALIDPARAM);
  SAB_CHECK(com(buf, 11, 7, 0, 0, p1, n1, p2, n2, 0) == (uint32_t)DSERR_INVALIDPARAM);
  SAB_CHECK(com(buf, 11, 7, 0, 90000, p1, n1, p2, n2, 0) == (uint32_t)DSERR_INVALIDPARAM);
  SAB_CHECK(com(buf, 11, 7, 0, 4, 0, n1, p2, n2, 0) == (uint32_t)DSERR_INVALIDPARAM);
  SAB_CHECK(com(buf, 19, 4, base - 4, 4, 0, 0) == (uint32_t)DSERR_INVALIDPARAM);

  /* Buffer caps. */
  {
    uint32_t caps = alloc_bytes(sizeof(ds_abi_buffercaps));
    sab_wr32(caps, sizeof(ds_abi_buffercaps));
    SAB_CHECK(com(buf, 3, 1, caps) == DS_OK);
    SAB_CHECK(sab_rd32(caps + 4) & DSBCAPS_CTRLVOLUME);
    SAB_CHECK(sab_rd32(caps + 4) & DSBCAPS_LOCSOFTWARE);
    SAB_CHECK(sab_rd32(caps + 8) == 88200);
  }

  SAB_CHECK(com(buf, 2, 0) == 0);
}

static uint32_t g_music;

static void test_controls(void) {
  uint32_t value = alloc_bytes(4);
  uint32_t plain;

  /* 4 seconds at 22050 Hz stereo 16-bit: long enough that the cursors never
   * wrap during the timing checks below. */
  g_music = create_buffer(make_desc(DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY |
                                        DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_CTRL3D,
                                    352800, make_wfx(2, 22050, 16)));

  SAB_CHECK(com(g_music, 15, 1, (uint32_t)(int32_t)-600) == DS_OK);
  SAB_CHECK(com(g_music, 6, 1, value) == DS_OK);
  SAB_CHECK((int32_t)sab_rd32(value) == -600);

  SAB_CHECK(com(g_music, 15, 1, (uint32_t)(int32_t)500) == DS_OK); /* clamps to 0 dB */
  SAB_CHECK(com(g_music, 6, 1, value) == DS_OK);
  SAB_CHECK((int32_t)sab_rd32(value) == 0);

  SAB_CHECK(com(g_music, 16, 1, 5000) == DS_OK);
  SAB_CHECK(com(g_music, 7, 1, value) == DS_OK);
  SAB_CHECK((int32_t)sab_rd32(value) == 5000);

  SAB_CHECK(com(g_music, 17, 1, 11025) == DS_OK);
  SAB_CHECK(com(g_music, 8, 1, value) == DS_OK);
  SAB_CHECK(sab_rd32(value) == 11025);
  SAB_CHECK(com(g_music, 17, 1, DSBFREQUENCY_ORIGINAL) == DS_OK);
  SAB_CHECK(com(g_music, 8, 1, value) == DS_OK);
  SAB_CHECK(sab_rd32(value) == 22050);
  SAB_CHECK(com(g_music, 17, 1, 1) == (uint32_t)DSERR_INVALIDPARAM);

  /* A primary buffer cannot be panned. */
  SAB_CHECK(com(g_primary, 16, 1, 1000) == (uint32_t)DSERR_INVALIDCALL);

  /* Buffers created without the control caps refuse the setters. */
  plain = create_buffer(make_desc(0, 4096, make_wfx(1, 11025, 8)));
  SAB_CHECK(com(plain, 15, 1, 0) == (uint32_t)DSERR_CONTROLUNAVAIL);
  SAB_CHECK(com(plain, 16, 1, 0) == (uint32_t)DSERR_CONTROLUNAVAIL);
  SAB_CHECK(com(plain, 17, 1, 8000) == (uint32_t)DSERR_CONTROLUNAVAIL);
  SAB_CHECK(com(plain, 14, 1, make_wfx(2, 22050, 16)) == DS_OK);
  {
    uint32_t fmt = alloc_bytes(sizeof(ds_abi_wfx)), written = alloc_bytes(4);
    SAB_CHECK(com(plain, 5, 3, fmt, 18, written) == DS_OK);
    SAB_CHECK(sab_rd16(fmt + 2) == 2);
    SAB_CHECK(sab_rd32(fmt + 4) == 22050);
    SAB_CHECK(sab_rd16(fmt + 14) == 16);
  }
  SAB_CHECK(com(plain, 2, 0) == 0);

  /* Format validation. */
  SAB_CHECK(com(g_music, 14, 1, make_wfx(3, 22050, 16)) == (uint32_t)DSERR_BADFORMAT);
  SAB_CHECK(com(g_music, 14, 1, make_wfx(2, 22050, 12)) == (uint32_t)DSERR_BADFORMAT);
}

static void get_position(uint32_t buf, uint32_t play_va, uint32_t write_va) {
  SAB_CHECK(com(buf, 4, 2, play_va, write_va) == DS_OK);
}

static void test_playback(int with_device) {
  uint32_t play = alloc_bytes(4), write = alloc_bytes(4), status = alloc_bytes(4);
  uint32_t p1v = alloc_bytes(4), n1v = alloc_bytes(4), p2v = alloc_bytes(4), n2v = alloc_bytes(4);
  uint32_t base, p0, p1, w1;

  (void)with_device;

  /* Remember where the audio lives: Lock on an already stopped buffer at
   * DSBLOCK_FROMWRITECURSOR must hand back base + write cursor. */
  SAB_CHECK(com(g_music, 11, 7, 0, 0, p1v, n1v, p2v, n2v, DSBLOCK_ENTIREBUFFER) == DS_OK);
  base = sab_rd32(p1v);
  SAB_CHECK(com(g_music, 19, 4, base, 352800, 0, 0) == DS_OK);

  SAB_CHECK(com(g_music, 9, 1, status) == DS_OK);
  SAB_CHECK(sab_rd32(status) == 0);
  SAB_CHECK(com(g_music, 12, 3, 0, 0, DSBPLAY_LOOPING) == DS_OK);
  SAB_CHECK(com(g_music, 9, 1, status) == DS_OK);
  SAB_CHECK(sab_rd32(status) & DSBSTATUS_PLAYING);
  SAB_CHECK(sab_rd32(status) & DSBSTATUS_LOOPING);

  get_position(g_music, play, write);
  p0 = sab_rd32(play);

  SDL_Delay(150);

  get_position(g_music, play, write);
  p1 = sab_rd32(play);
  w1 = sab_rd32(write);

  /* The play cursor must move in real time and the write cursor must lead it
   * (about 15 ms at 88200 bytes/s, i.e. well under a second of audio). */
  SAB_CHECK(p1 != p0);
  SAB_CHECK(p1 > 1000);
  SAB_CHECK(p1 < 352800);
  SAB_CHECK(w1 > p1);
  SAB_CHECK(w1 - p1 < 352800 / 2);

  /* Play while playing just updates the loop flag and keeps the position. */
  SAB_CHECK(com(g_music, 12, 3, 0, 0, 0) == DS_OK);
  SAB_CHECK(com(g_music, 9, 1, status) == DS_OK);
  SAB_CHECK(sab_rd32(status) & DSBSTATUS_PLAYING);
  SAB_CHECK(!(sab_rd32(status) & DSBSTATUS_LOOPING));

  SAB_CHECK(com(g_music, 12, 3, 1, 0, 0) == (uint32_t)DSERR_INVALIDPARAM);

  SAB_CHECK(com(g_music, 18, 0) == DS_OK);
  SAB_CHECK(com(g_music, 9, 1, status) == DS_OK);
  SAB_CHECK(!(sab_rd32(status) & DSBSTATUS_PLAYING));

  get_position(g_music, play, write);
  p0 = sab_rd32(play);
  SDL_Delay(60);
  get_position(g_music, play, write);
  SAB_CHECK(sab_rd32(play) == p0); /* a stopped buffer does not advance */

  /* DSBLOCK_FROMWRITECURSOR starts at the write cursor. */
  if (sab_rd32(write) + 64u <= 352800u) {
    SAB_CHECK(com(g_music, 11, 7, 0, 64, p1v, n1v, p2v, n2v, DSBLOCK_FROMWRITECURSOR) == DS_OK);
    SAB_CHECK(sab_rd32(p1v) == base + sab_rd32(write));
    SAB_CHECK(sab_rd32(n1v) == 64);
    SAB_CHECK(com(g_music, 19, 4, sab_rd32(p1v), 64, 0, 0) == DS_OK);
  }

  /* SetCurrentPosition rewinds. */
  SAB_CHECK(com(g_music, 13, 1, 0) == DS_OK);
  get_position(g_music, play, write);
  SAB_CHECK(sab_rd32(play) == 0);
  SAB_CHECK(com(g_music, 13, 1, 352800) == (uint32_t)DSERR_INVALIDPARAM);
}

static void test_play_through(void) {
  /* A 100 ms buffer played without looping must clear PLAYING when the mixer
   * has consumed it, with a device or on the timer fallback. */
  uint32_t buf = create_buffer(make_desc(DSBCAPS_CTRLVOLUME, 8820, make_wfx(2, 22050, 16)));
  uint32_t status = alloc_bytes(4);

  SAB_CHECK(com(buf, 12, 3, 0, 0, 0) == DS_OK);
  SAB_CHECK(com(buf, 9, 1, status) == DS_OK);
  SAB_CHECK(sab_rd32(status) & DSBSTATUS_PLAYING);

  for (int i = 0; i < 100; ++i) {
    SDL_Delay(20);
    SAB_CHECK(com(buf, 9, 1, status) == DS_OK);
    if (!(sab_rd32(status) & DSBSTATUS_PLAYING)) break;
  }
  SAB_CHECK(!(sab_rd32(status) & DSBSTATUS_PLAYING));

  /* Playing again after the end restarts from the beginning. */
  SAB_CHECK(com(buf, 12, 3, 0, 0, 0) == DS_OK);
  SAB_CHECK(com(buf, 9, 1, status) == DS_OK);
  SAB_CHECK(sab_rd32(status) & DSBSTATUS_PLAYING);
  SAB_CHECK(com(buf, 18, 0) == DS_OK);
  SAB_CHECK(com(buf, 2, 0) == 0);
}

static void test_duplicate(void) {
  uint32_t out = alloc_bytes(4);
  uint32_t p1 = alloc_bytes(4), n1 = alloc_bytes(4), p2 = alloc_bytes(4), n2 = alloc_bytes(4);
  uint32_t dup, orig_base, dup_base;

  SAB_CHECK(com(g_ds, 5, 2, g_music, out) == DS_OK);
  dup = sab_rd32(out);
  SAB_CHECK(dup != 0 && dup != g_music);

  SAB_CHECK(com(g_music, 11, 7, 0, 64, p1, n1, p2, n2, 0) == DS_OK);
  orig_base = sab_rd32(p1);
  SAB_CHECK(com(dup, 11, 7, 0, 64, p1, n1, p2, n2, 0) == DS_OK);
  dup_base = sab_rd32(p1);
  SAB_CHECK(orig_base == dup_base); /* same audio memory */
  SAB_CHECK(com(g_music, 19, 4, orig_base, 64, 0, 0) == DS_OK);
  SAB_CHECK(com(dup, 19, 4, dup_base, 64, 0, 0) == DS_OK);

  /* The duplicate starts stopped. */
  {
    uint32_t status = alloc_bytes(4);
    SAB_CHECK(com(dup, 9, 1, status) == DS_OK);
    SAB_CHECK(sab_rd32(status) == 0);
  }

  /* Duplicating a primary buffer is invalid. */
  SAB_CHECK(com(g_ds, 5, 2, g_primary, out) == (uint32_t)DSERR_INVALIDPARAM);

  SAB_CHECK(com(dup, 2, 0) == 0);
  /* The original's data is still valid after the duplicate is gone. */
  SAB_CHECK(com(g_music, 11, 7, 0, 16, p1, n1, p2, n2, 0) == DS_OK);
  SAB_CHECK(com(g_music, 19, 4, sab_rd32(p1), 16, 0, 0) == DS_OK);
}

static void test_query_interfaces(void) {
  static const uint8_t iid_notify[16] = DS_IID_NOTIFY_BYTES;
  static const uint8_t iid_3dbuffer[16] = DS_IID_3DBUFFER_BYTES;
  static const uint8_t iid_3dlistener[16] = DS_IID_3DLISTENER_BYTES;
  uint32_t out = alloc_bytes(4), notify, b3d, listener, vec;

  /* IDirectSoundNotify (buffer created with DSBCAPS_CTRLPOSITIONNOTIFY). */
  SAB_CHECK(com(g_music, 0, 2, make_iid(iid_notify), out) == DS_OK);
  notify = sab_rd32(out);
  SAB_CHECK(notify != 0);

  {
    uint32_t positions = alloc_bytes(2 * 8);
    sab_wr32(positions + 0, 0);
    sab_wr32(positions + 4, 0x00000123);
    sab_wr32(positions + 8, DSBPN_OFFSETSTOP);
    sab_wr32(positions + 12, 0x00000456);
    SAB_CHECK(com(notify, 3, 2, 2, positions) == DS_OK); /* recorded, never signalled */
    SAB_CHECK(com(notify, 3, 2, 0, 0) == DS_OK);
  }
  /* Repeated QueryInterface returns the same interface object. */
  SAB_CHECK(com(g_music, 0, 2, make_iid(iid_notify), out) == DS_OK);
  SAB_CHECK(sab_rd32(out) == notify);
  SAB_CHECK(com(notify, 2, 0) == 2);
  SAB_CHECK(com(notify, 2, 0) == 1);
  /* The buffer survives its extra interface references. */

  /* IDirectSound3DBuffer. */
  SAB_CHECK(com(g_music, 0, 2, make_iid(iid_3dbuffer), out) == DS_OK);
  b3d = sab_rd32(out);
  SAB_CHECK(b3d != 0);
  SAB_CHECK(com(b3d, 19, 4, f2u(10.0f), f2u(0.0f), f2u(-2.0f), DS3D_IMMEDIATE) == DS_OK); /* SetPosition */
  vec = alloc_bytes(12);
  SAB_CHECK(com(b3d, 10, 1, vec) == DS_OK); /* GetPosition */
  SAB_CHECK(u2f(sab_rd32(vec + 0)) == 10.0f);
  SAB_CHECK(u2f(sab_rd32(vec + 8)) == -2.0f);
  SAB_CHECK(com(b3d, 16, 2, f2u(50.0f), DS3D_IMMEDIATE) == DS_OK); /* SetMaxDistance */
  {
    uint32_t d = alloc_bytes(4);
    SAB_CHECK(com(b3d, 7, 1, d) == DS_OK); /* GetMaxDistance */
    SAB_CHECK(u2f(sab_rd32(d)) == 50.0f);
  }
  SAB_CHECK(com(b3d, 18, 2, DS3DMODE_NORMAL, DS3D_IMMEDIATE) == DS_OK); /* SetMode */
  SAB_CHECK(com(b3d, 2, 0) == 1);

  /* IDirectSound3DListener on the primary buffer. */
  SAB_CHECK(com(g_primary, 0, 2, make_iid(iid_3dlistener), out) == DS_OK);
  listener = sab_rd32(out);
  SAB_CHECK(listener != 0);
  SAB_CHECK(com(listener, 14, 4, f2u(1.0f), f2u(2.0f), f2u(3.0f), DS3D_IMMEDIATE) == DS_OK); /* SetPosition */
  SAB_CHECK(com(listener, 7, 1, vec) == DS_OK); /* GetPosition */
  SAB_CHECK(u2f(sab_rd32(vec + 0)) == 1.0f);
  SAB_CHECK(u2f(sab_rd32(vec + 4)) == 2.0f);
  SAB_CHECK(u2f(sab_rd32(vec + 8)) == 3.0f);
  SAB_CHECK(com(listener, 11, 2, f2u(0.75f), DS3D_IMMEDIATE) == DS_OK); /* SetDistanceFactor */
  {
    uint32_t d = alloc_bytes(4);
    SAB_CHECK(com(listener, 4, 1, d) == DS_OK);
    SAB_CHECK(u2f(sab_rd32(d)) == 0.75f);
  }
  SAB_CHECK(com(listener, 17, 0) == DS_OK); /* CommitDeferredSettings */
  SAB_CHECK(com(listener, 2, 0) == 1);

  /* A secondary buffer is not a listener. */
  SAB_CHECK(com(g_music, 0, 2, make_iid(iid_3dlistener), out) == (uint32_t)DS_E_NOINTERFACE);
}

static void test_cursor_model(void) {
  /* Mimics a streaming loop: the write cursor must always stay ahead of the
   * play cursor by the mix-ahead margin, and the play cursor must advance. */
  const uint32_t total = 176400; /* 2 s at 22050 Hz stereo 16-bit */
  uint32_t buf = create_buffer(make_desc(DSBCAPS_CTRLVOLUME, total, make_wfx(2, 22050, 16)));
  uint32_t play = alloc_bytes(4), write = alloc_bytes(4);
  uint32_t prev_play;

  SAB_CHECK(com(buf, 12, 3, 0, 0, DSBPLAY_LOOPING) == DS_OK);
  get_position(buf, play, write);
  prev_play = sab_rd32(play);

  for (int i = 0; i < 20; ++i) {
    uint32_t p, w, gap, advance;
    SDL_Delay(10);
    get_position(buf, play, write);
    p = sab_rd32(play);
    w = sab_rd32(write);
    gap = (w + total - p) % total;
    SAB_CHECK(gap >= 500 && gap <= 5000); /* about 15 ms of audio */
    advance = (p + total - prev_play) % total;
    SAB_CHECK(advance < total / 2); /* moved forward, not backwards */
    prev_play = p;
  }

  SAB_CHECK(com(buf, 18, 0) == DS_OK);
  SAB_CHECK(com(buf, 2, 0) == 0);
}

static void test_primary_recreate(void) {
  /* Releasing the primary must free the device slot so another primary can be
   * created (the game may reconfigure its output). */
  SAB_CHECK(com(g_primary, 2, 0) == 0);
  g_primary = create_buffer(make_desc(DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRLVOLUME, 0, 0));
  SAB_CHECK(com(g_primary, 14, 1, make_wfx(2, 44100, 16)) == DS_OK);
  SAB_CHECK(com(g_primary, 2, 0) == 0);
}

int main(int argc, char** argv) {
  int no_device = argc > 1 && strcmp(argv[1], "nodevice") == 0;

  if (no_device) setenv("SAB_DSOUND_NODEVICE", "1", 1);
  sab_test_init();
  sab_register_dsound();

  test_create();
  test_caps_and_level();
  test_primary_format();
  test_lock_unlock();
  test_controls();
  test_playback(!no_device);
  test_play_through();
  test_duplicate();
  test_query_interfaces();
  test_cursor_model();
  test_primary_recreate();

  printf("dsound api test passed (%s)\n", no_device ? "no device" : "dummy device");
  return 0;
}
