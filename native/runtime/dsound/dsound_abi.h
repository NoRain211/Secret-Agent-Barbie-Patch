/* DirectSound 7 guest ABI: the exact 32-bit layouts of the structures and
 * COM vtables the game sees, plus the DirectSound constants it was built
 * against. Everything here is a value layout copied in and out of guest
 * memory; host code never stores a host pointer in guest memory.
 *
 * Reference: /usr/share/mingw-w64/include/dsound.h (DirectX 7 order).
 * Alignment: guest structures with a 1-byte packing attribute so that
 * sizeof and the logical DirectX size agree (WAVEFORMATEX is 18 bytes, not
 * 20). Runtime code never dereferences these; it uses sab_rd32/wr32.
 */
#ifndef SAB_DSOUND_ABI_H
#define SAB_DSOUND_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DS_ABI_PACKED __attribute__((packed))

/* ── HRESULTs ──────────────────────────────────────────────────────────── */
#define DS_OK ((int32_t)0)
#define DS_E_NOINTERFACE ((int32_t)0x80004002) /* E_NOINTERFACE */
#define DS_E_INVALIDARG ((int32_t)0x80070057)  /* E_INVALIDARG */
#define DS_E_OUTOFMEMORY ((int32_t)0x8007000E) /* E_OUTOFMEMORY */
#define DS_E_FAIL ((int32_t)0x80004005)        /* E_FAIL */

#define DSERR_INVALIDPARAM DS_E_INVALIDARG
#define DSERR_OUTOFMEMORY DS_E_OUTOFMEMORY
#define DSERR_GENERIC DS_E_FAIL
#define DSERR_NOINTERFACE DS_E_NOINTERFACE
#define DSERR_CONTROLUNAVAIL ((int32_t)0x8878001E)     /* MAKE_DSHRESULT(30) */
#define DSERR_INVALIDCALL ((int32_t)0x88780032)        /* MAKE_DSHRESULT(50) */
#define DSERR_PRIOLEVELNEEDED ((int32_t)0x88780046)    /* MAKE_DSHRESULT(70) */
#define DSERR_BADFORMAT ((int32_t)0x88780064)          /* MAKE_DSHRESULT(100) */
#define DSERR_NODRIVER ((int32_t)0x88780078)           /* MAKE_DSHRESULT(120) */
#define DSERR_ALREADYINITIALIZED ((int32_t)0x88780082) /* MAKE_DSHRESULT(130) */
#define DSERR_BUFFERLOST ((int32_t)0x88780096)         /* MAKE_DSHRESULT(150) */
#define DSERR_PRIORITY ((int32_t)0x887800A0)           /* MAKE_DSHRESULT(160) */
#define DSERR_UNINITIALIZED ((int32_t)0x887800AA)      /* MAKE_DSHRESULT(170) */
#define DSERR_NOAGGREGATION ((int32_t)0x80040110)      /* CLASS_E_NOAGGREGATION */

/* ── DirectSound enums / flags (DirectX 7) ─────────────────────────────── */
#define DSSCL_NORMAL 1
#define DSSCL_PRIORITY 2
#define DSSCL_EXCLUSIVE 3
#define DSSCL_WRITEPRIMARY 4

#define DSCAPS_PRIMARYMONO 0x00000001u
#define DSCAPS_PRIMARYSTEREO 0x00000002u
#define DSCAPS_PRIMARY8BIT 0x00000004u
#define DSCAPS_PRIMARY16BIT 0x00000008u
#define DSCAPS_CONTINUOUSRATE 0x00000010u
#define DSCAPS_EMULDRIVER 0x00000020u
#define DSCAPS_CERTIFIED 0x00000040u
#define DSCAPS_SECONDARYMONO 0x00000100u
#define DSCAPS_SECONDARYSTEREO 0x00000200u
#define DSCAPS_SECONDARY8BIT 0x00000400u
#define DSCAPS_SECONDARY16BIT 0x00000800u

#define DSBCAPS_PRIMARYBUFFER 0x00000001u
#define DSBCAPS_STATIC 0x00000002u
#define DSBCAPS_LOCHARDWARE 0x00000004u
#define DSBCAPS_LOCSOFTWARE 0x00000008u
#define DSBCAPS_CTRL3D 0x00000010u
#define DSBCAPS_CTRLFREQUENCY 0x00000020u
#define DSBCAPS_CTRLPAN 0x00000040u
#define DSBCAPS_CTRLVOLUME 0x00000080u
#define DSBCAPS_CTRLDEFAULT 0x000000E0u
#define DSBCAPS_CTRLPOSITIONNOTIFY 0x00000100u
#define DSBCAPS_STICKYFOCUS 0x00004000u
#define DSBCAPS_GLOBALFOCUS 0x00008000u
#define DSBCAPS_GETCURRENTPOSITION2 0x00010000u
#define DSBCAPS_MUTE3DATMAXDISTANCE 0x00020000u
#define DSBCAPS_LOCDEFER 0x00040000u

#define DSBPLAY_LOOPING 0x00000001u
#define DSBPLAY_LOCHARDWARE 0x00000002u
#define DSBPLAY_LOCSOFTWARE 0x00000004u

#define DSBSTATUS_PLAYING 0x00000001u
#define DSBSTATUS_BUFFERLOST 0x00000002u
#define DSBSTATUS_LOOPING 0x00000004u
#define DSBSTATUS_LOCHARDWARE 0x00000008u
#define DSBSTATUS_LOCSOFTWARE 0x00000010u
#define DSBSTATUS_TERMINATED 0x00000020u

#define DSBLOCK_FROMWRITECURSOR 0x00000001u
#define DSBLOCK_ENTIREBUFFER 0x00000002u

#define DSBVOLUME_MAX 0
#define DSBVOLUME_MIN (-10000)
#define DSBPAN_LEFT (-10000)
#define DSBPAN_CENTER 0
#define DSBPAN_RIGHT 10000
#define DSBFREQUENCY_MIN 100
#define DSBFREQUENCY_MAX 200000
#define DSBFREQUENCY_ORIGINAL 0

#define DSBSIZE_MIN 4u
#define DSBSIZE_MAX 0x0FFFFFFFu

#define DSBPN_OFFSETSTOP (-1)
#define DSBNOTIFICATIONS_MAX 100000u

#define DSSPEAKER_DIRECTOUT 0
#define DSSPEAKER_HEADPHONE 1
#define DSSPEAKER_MONO 2
#define DSSPEAKER_QUAD 3
#define DSSPEAKER_STEREO 4
#define DSSPEAKER_SURROUND 5
#define DSSPEAKER_5POINT1 6
#define DSSPEAKER_GEOMETRY_MIN 0x00000005
#define DSSPEAKER_GEOMETRY_NARROW 0x0000000A
#define DSSPEAKER_GEOMETRY_WIDE 0x00000014
#define DSSPEAKER_GEOMETRY_MAX 0x000000B4
#define DSSPEAKER_COMBINED(c, g) ((uint32_t)((uint8_t)(c) | ((uint32_t)((uint8_t)(g)) << 16)))

#define DS3DMODE_NORMAL 0x00000000u
#define DS3DMODE_HEADRELATIVE 0x00000001u
#define DS3DMODE_DISABLE 0x00000002u
#define DS3D_IMMEDIATE 0
#define DS3D_DEFERRED 1
#define DS3D_DEFAULTMINDISTANCE 1.0f
#define DS3D_DEFAULTMAXDISTANCE 1000000000.0f
#define DS3D_DEFAULTCONEOUTSIDEVOLUME DSBVOLUME_MAX

#define WAVE_FORMAT_PCM 0x0001u

#define DS_CERTIFIED 0

/* ── Guest structures (exact DirectX 7 layouts) ────────────────────────── */
typedef struct ds_abi_guid {
  uint32_t data1;
  uint16_t data2;
  uint16_t data3;
  uint8_t data4[8];
} DS_ABI_PACKED ds_abi_guid;
_Static_assert(sizeof(ds_abi_guid) == 16, "GUID is 16 bytes");

/* WAVEFORMATEX: 18 bytes on the wire (the trailing cbSize is a WORD, so the
 * natural C size would be 20; the guest allocated 18 or sizeof(WAVEFORMATEX)
 * from its own 32-bit compiler, which is 18). */
typedef struct ds_abi_wfx {
  uint16_t format_tag;
  uint16_t channels;
  uint32_t samples_per_sec;
  uint32_t avg_bytes_per_sec;
  uint16_t block_align;
  uint16_t bits_per_sample;
  uint16_t cb_size;
} DS_ABI_PACKED ds_abi_wfx;
_Static_assert(sizeof(ds_abi_wfx) == 18, "WAVEFORMATEX is 18 bytes");
_Static_assert(offsetof(ds_abi_wfx, samples_per_sec) == 4, "nSamplesPerSec offset");
_Static_assert(offsetof(ds_abi_wfx, avg_bytes_per_sec) == 8, "nAvgBytesPerSec offset");
_Static_assert(offsetof(ds_abi_wfx, bits_per_sample) == 14, "wBitsPerSample offset");
_Static_assert(offsetof(ds_abi_wfx, cb_size) == 16, "cbSize offset");

/* DSBUFFERDESC (DirectX 7): 36 bytes; DSBUFFERDESC1 shares the first 20. */
typedef struct ds_abi_bufferdesc {
  uint32_t size;
  uint32_t flags;
  uint32_t bytes;
  uint32_t reserved;
  uint32_t wfx; /* LPWAVEFORMATEX guest VA */
  ds_abi_guid guid_3d_algorithm;
} DS_ABI_PACKED ds_abi_bufferdesc;
_Static_assert(sizeof(ds_abi_bufferdesc) == 36, "DSBUFFERDESC is 36 bytes");
_Static_assert(offsetof(ds_abi_bufferdesc, wfx) == 16, "lpwfxFormat offset");
_Static_assert(offsetof(ds_abi_bufferdesc, guid_3d_algorithm) == 20, "guid3DAlgorithm offset");

typedef struct ds_abi_buffercaps {
  uint32_t size;
  uint32_t flags;
  uint32_t bytes;
  uint32_t unlock_transfer_rate;
  uint32_t play_cpu_overhead;
} DS_ABI_PACKED ds_abi_buffercaps;
_Static_assert(sizeof(ds_abi_buffercaps) == 20, "DSBCAPS is 20 bytes");

typedef struct ds_abi_caps {
  uint32_t size;
  uint32_t flags;
  uint32_t min_secondary_rate;
  uint32_t max_secondary_rate;
  uint32_t primary_buffers;
  uint32_t max_hw_mixing_all;
  uint32_t max_hw_mixing_static;
  uint32_t max_hw_mixing_streaming;
  uint32_t free_hw_mixing_all;
  uint32_t free_hw_mixing_static;
  uint32_t free_hw_mixing_streaming;
  uint32_t max_hw_3d_all;
  uint32_t max_hw_3d_static;
  uint32_t max_hw_3d_streaming;
  uint32_t free_hw_3d_all;
  uint32_t free_hw_3d_static;
  uint32_t free_hw_3d_streaming;
  uint32_t total_hw_mem_bytes;
  uint32_t free_hw_mem_bytes;
  uint32_t max_contig_free_hw_mem_bytes;
  uint32_t unlock_transfer_rate_hw;
  uint32_t play_cpu_overhead_sw;
  uint32_t reserved1;
  uint32_t reserved2;
} DS_ABI_PACKED ds_abi_caps;
_Static_assert(sizeof(ds_abi_caps) == 96, "DSCAPS is 96 bytes");
_Static_assert(offsetof(ds_abi_caps, min_secondary_rate) == 8, "dwMinSecondarySampleRate offset");
_Static_assert(offsetof(ds_abi_caps, primary_buffers) == 16, "dwPrimaryBuffers offset");
_Static_assert(offsetof(ds_abi_caps, total_hw_mem_bytes) == 68, "dwTotalHwMemBytes offset");

typedef struct ds_abi_positionnotify {
  uint32_t offset;
  uint32_t event;
} DS_ABI_PACKED ds_abi_positionnotify;
_Static_assert(sizeof(ds_abi_positionnotify) == 8, "DSBPOSITIONNOTIFY is 8 bytes");

typedef struct ds_abi_d3dvector {
  float x, y, z;
} DS_ABI_PACKED ds_abi_d3dvector;
_Static_assert(sizeof(ds_abi_d3dvector) == 12, "D3DVECTOR is 12 bytes");

typedef struct ds_abi_3dbuffer {
  uint32_t size;
  ds_abi_d3dvector position;
  ds_abi_d3dvector velocity;
  uint32_t inside_cone_angle;
  uint32_t outside_cone_angle;
  ds_abi_d3dvector cone_orientation;
  int32_t cone_outside_volume;
  float min_distance;
  float max_distance;
  uint32_t mode;
} DS_ABI_PACKED ds_abi_3dbuffer;
_Static_assert(sizeof(ds_abi_3dbuffer) == 64, "DS3DBUFFER is 64 bytes");
_Static_assert(offsetof(ds_abi_3dbuffer, inside_cone_angle) == 28, "dwInsideConeAngle offset");
_Static_assert(offsetof(ds_abi_3dbuffer, mode) == 60, "dwMode offset");

typedef struct ds_abi_3dlistener {
  uint32_t size;
  ds_abi_d3dvector position;
  ds_abi_d3dvector velocity;
  ds_abi_d3dvector orient_front;
  ds_abi_d3dvector orient_top;
  float distance_factor;
  float rolloff_factor;
  float doppler_factor;
} DS_ABI_PACKED ds_abi_3dlistener;
_Static_assert(sizeof(ds_abi_3dlistener) == 64, "DS3DLISTENER is 64 bytes");
_Static_assert(offsetof(ds_abi_3dlistener, distance_factor) == 52, "flDistanceFactor offset");

/* ── Interface identifiers (DirectX 7 GUIDs, guest byte order) ─────────── */
#define DS_IID_UNKNOWN_BYTES \
  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
#define DS_IID_DSOUND_BYTES \
  { 0x83, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }
#define DS_IID_DSOUND8_BYTES \
  { 0x3F, 0xCC, 0x01, 0x39, 0xB5, 0x84, 0xA4, 0x4F, 0xBA, 0x35, 0xAA, 0x81, 0x72, 0xB8, 0xA0, 0x9B }
#define DS_IID_BUFFER_BYTES \
  { 0x85, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }
#define DS_IID_NOTIFY_BYTES \
  { 0x83, 0x07, 0x21, 0xB0, 0xCD, 0x89, 0xD0, 0x11, 0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16 }
#define DS_IID_3DBUFFER_BYTES \
  { 0x86, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }
#define DS_IID_3DLISTENER_BYTES \
  { 0x84, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11, 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 }

#ifdef __cplusplus
}
#endif
#endif
