/* Internal declarations for the DirectDraw 7 module.
 *
 * Guest structures are written out explicitly with 32-bit layout: the host is
 * 64-bit but the game's structures are 32-bit, so no host pointer may appear
 * in them. Sizes are checked with _Static_assert in ddraw_guest.c.
 */
#ifndef SAB_DDRAW_INTERNAL_H
#define SAB_DDRAW_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "sab/gfx.h"
#include "sab/guest.h"

/* ── HRESULTs ─────────────────────────────────────────────────────────── */
#define SAB_DD_OK 0u
#define SAB_S_FALSE 1u
#define SAB_E_NOTIMPL 0x80004001u
#define SAB_E_NOINTERFACE 0x80004002u
#define SAB_E_FAIL 0x80004005u
#define SAB_E_INVALIDARG 0x80070057u
#define SAB_E_OUTOFMEMORY 0x8007000Eu
#define SAB_DDERR(code) (0x88760000u | (uint32_t)(code))

#define SAB_DDERR_INVALIDPARAMS SAB_E_INVALIDARG
#define SAB_DDERR_UNSUPPORTED SAB_E_NOTIMPL
#define SAB_DDERR_CANNOTATTACHSURFACE SAB_DDERR(10)
#define SAB_DDERR_INVALIDOBJECT SAB_DDERR(130)
#define SAB_DDERR_INVALIDPIXELFORMAT SAB_DDERR(145)
#define SAB_DDERR_INVALIDRECT SAB_DDERR(150)
#define SAB_DDERR_NOCOOPERATIVELEVELSET SAB_DDERR(212)
#define SAB_DDERR_NOCOLORKEY SAB_DDERR(215)
#define SAB_DDERR_NOCLIPLIST SAB_DDERR(205)
#define SAB_DDERR_NOCLIPPERATTACHED SAB_DDERR(568)
#define SAB_DDERR_NOHWND SAB_DDERR(569)
#define SAB_DDERR_NOEXCLUSIVEMODE SAB_DDERR(225)
#define SAB_DDERR_NOTFOUND SAB_DDERR(255)
#define SAB_DDERR_OUTOFMEMORY SAB_E_OUTOFMEMORY
#define SAB_DDERR_OUTOFVIDEOMEMORY SAB_DDERR(380)
#define SAB_DDERR_COLORKEYNOTSET SAB_DDERR(400)
#define SAB_DDERR_SURFACEALREADYATTACHED SAB_DDERR(410)
#define SAB_DDERR_SURFACEBUSY SAB_DDERR(430)
#define SAB_DDERR_SURFACELOST SAB_DDERR(450)
#define SAB_DDERR_SURFACENOTATTACHED SAB_DDERR(460)
#define SAB_DDERR_WASSTILLDRAWING SAB_DDERR(540)
#define SAB_DDERR_INVALIDDIRECTDRAWGUID SAB_DDERR(561)
#define SAB_DDERR_NOFLIPHW SAB_DDERR(230)
#define SAB_DDERR_NOTFLIPPABLE SAB_DDERR(582)
#define SAB_DDERR_UNSUPPORTEDMODE SAB_DDERR(590)

/* ── DirectDraw constants used by the module ──────────────────────────── */
#define SAB_DDSCAPS_ALPHA 0x00000002u
#define SAB_DDSCAPS_BACKBUFFER 0x00000004u
#define SAB_DDSCAPS_COMPLEX 0x00000008u
#define SAB_DDSCAPS_FLIP 0x00000010u
#define SAB_DDSCAPS_FRONTBUFFER 0x00000020u
#define SAB_DDSCAPS_OFFSCREENPLAIN 0x00000040u
#define SAB_DDSCAPS_OVERLAY 0x00000080u
#define SAB_DDSCAPS_PALETTE 0x00000100u
#define SAB_DDSCAPS_PRIMARYSURFACE 0x00000200u
#define SAB_DDSCAPS_SYSTEMMEMORY 0x00000800u
#define SAB_DDSCAPS_TEXTURE 0x00001000u
#define SAB_DDSCAPS_3DDEVICE 0x00002000u
#define SAB_DDSCAPS_VIDEOMEMORY 0x00004000u
#define SAB_DDSCAPS_VISIBLE 0x00008000u
#define SAB_DDSCAPS_WRITEONLY 0x00010000u
#define SAB_DDSCAPS_ZBUFFER 0x00020000u
#define SAB_DDSCAPS_OWNDC 0x00040000u
#define SAB_DDSCAPS_MIPMAP 0x00400000u
#define SAB_DDSCAPS_LOCALVIDMEM 0x10000000u

#define SAB_DDSD_CAPS 0x00000001u
#define SAB_DDSD_HEIGHT 0x00000002u
#define SAB_DDSD_WIDTH 0x00000004u
#define SAB_DDSD_PITCH 0x00000008u
#define SAB_DDSD_BACKBUFFERCOUNT 0x00000020u
#define SAB_DDSD_ZBUFFERBITDEPTH 0x00000040u
#define SAB_DDSD_ALPHABITDEPTH 0x00000080u
#define SAB_DDSD_LPSURFACE 0x00000800u
#define SAB_DDSD_PIXELFORMAT 0x00001000u
#define SAB_DDSD_CKDESTOVERLAY 0x00002000u
#define SAB_DDSD_CKDESTBLT 0x00004000u
#define SAB_DDSD_CKSRCOVERLAY 0x00008000u
#define SAB_DDSD_CKSRCBLT 0x00010000u
#define SAB_DDSD_MIPMAPCOUNT 0x00020000u
#define SAB_DDSD_REFRESHRATE 0x00040000u
#define SAB_DDSD_LINEARSIZE 0x00080000u
#define SAB_DDSD_DEPTH 0x00800000u

#define SAB_DDPF_ALPHAPIXELS 0x00000001u
#define SAB_DDPF_ALPHA 0x00000002u
#define SAB_DDPF_FOURCC 0x00000004u
#define SAB_DDPF_PALETTEINDEXED8 0x00000020u
#define SAB_DDPF_RGB 0x00000040u
#define SAB_DDPF_ZBUFFER 0x00000400u

#define SAB_DDBLT_ALPHASRC 0x00000020u
#define SAB_DDBLT_ALPHASRCCONSTOVERRIDE 0x00000040u
#define SAB_DDBLT_COLORFILL 0x00000400u
#define SAB_DDBLT_DDFX 0x00000800u
#define SAB_DDBLT_KEYDEST 0x00002000u
#define SAB_DDBLT_KEYSRC 0x00008000u
#define SAB_DDBLT_KEYSRCOVERRIDE 0x00010000u
#define SAB_DDBLT_WAIT 0x01000000u
#define SAB_DDBLT_DEPTHFILL 0x02000000u
#define SAB_DDBLT_DONOTWAIT 0x08000000u

#define SAB_DDBLTFAST_NOCOLORKEY 0x00000000u
#define SAB_DDBLTFAST_SRCCOLORKEY 0x00000001u
#define SAB_DDBLTFAST_DESTCOLORKEY 0x00000002u
#define SAB_DDBLTFAST_WAIT 0x00000010u

#define SAB_DDFLIP_WAIT 0x00000001u
#define SAB_DDFLIP_NOVSYNC 0x00000008u

#define SAB_DDLOCK_WAIT 0x00000001u
#define SAB_DDLOCK_READONLY 0x00000010u
#define SAB_DDLOCK_WRITEONLY 0x00000020u

#define SAB_DDCKEY_SRCBLT 0x00000008u
#define SAB_DDCKEY_DESTBLT 0x00000002u

#define SAB_DDPCAPS_4BIT 0x00000001u
#define SAB_DDPCAPS_8BIT 0x00000004u
#define SAB_DDPCAPS_INITIALIZE 0x00000008u
#define SAB_DDPCAPS_ALLOW256 0x00000040u

#define SAB_DDCAPS_3D 0x00000001u
#define SAB_DDCAPS_BLT 0x00000040u
#define SAB_DDCAPS_BLTCOLORFILL 0x04000000u
#define SAB_DDCAPS_BLTSTRETCH 0x00000200u
#define SAB_DDCAPS_CANBLTSYSMEM 0x80000000u
#define SAB_DDCAPS_COLORKEY 0x00400000u
#define SAB_DDCAPS_COLORKEYHWASSIST 0x01000000u
#define SAB_DDCAPS_GDI 0x00000400u
#define SAB_DDCAPS_PALETTE 0x00008000u
#define SAB_DDCAPS_READSCANLINE 0x00020000u
#define SAB_DDCAPS_ZBLTS 0x00100000u

#define SAB_DDCAPS2_CANRENDERWINDOWED 0x00080000u
#define SAB_DDCAPS2_NOPAGELOCKREQUIRED 0x00000800u
#define SAB_DDCAPS2_WIDESURFACES 0x00001000u

#define SAB_DDBD_1 0x00000001u
#define SAB_DDBD_2 0x00000002u
#define SAB_DDBD_4 0x00000004u
#define SAB_DDBD_8 0x00000008u
#define SAB_DDBD_16 0x00000010u
#define SAB_DDBD_24 0x00000040u
#define SAB_DDBD_32 0x00000100u

/* ── Guest (32-bit) structures ────────────────────────────────────────── */
#pragma pack(push, 4)
struct sab_dd_pixelformat {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwFourCC;
  uint32_t dwRGBBitCount;
  uint32_t dwRBitMask;
  uint32_t dwGBitMask;
  uint32_t dwBBitMask;
  uint32_t dwRGBAlphaBitMask;
};

struct sab_dd_colorkey {
  uint32_t dwColorSpaceLowValue;
  uint32_t dwColorSpaceHighValue;
};

struct sab_dd_caps2 {
  uint32_t dwCaps;
  uint32_t dwCaps2;
  uint32_t dwCaps3;
  uint32_t dwCaps4;
};

struct sab_dd_surfacedesc2 {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwHeight;
  uint32_t dwWidth;
  int32_t lPitch;
  uint32_t dwBackBufferCount;
  union {
    uint32_t dwMipMapCount;
    uint32_t dwRefreshRate;
  };
  uint32_t dwAlphaBitDepth;
  uint32_t dwReserved;
  uint32_t lpSurface;
  struct sab_dd_colorkey ddckCKDestOverlay;
  struct sab_dd_colorkey ddckCKDestBlt;
  struct sab_dd_colorkey ddckCKSrcOverlay;
  struct sab_dd_colorkey ddckCKSrcBlt;
  struct sab_dd_pixelformat ddpfPixelFormat;
  struct sab_dd_caps2 ddsCaps;
  uint32_t dwTextureStage;
};

struct sab_dd_surfacedesc1 {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwHeight;
  uint32_t dwWidth;
  int32_t lPitch;
  uint32_t dwBackBufferCount;
  union {
    uint32_t dwMipMapCount;
    uint32_t dwRefreshRate;
  };
  uint32_t dwAlphaBitDepth;
  uint32_t dwReserved;
  uint32_t lpSurface;
  struct sab_dd_colorkey ddckCKDestOverlay;
  struct sab_dd_colorkey ddckCKDestBlt;
  struct sab_dd_colorkey ddckCKSrcOverlay;
  struct sab_dd_colorkey ddckCKSrcBlt;
  struct sab_dd_pixelformat ddpfPixelFormat;
  uint32_t ddsCaps; /* DDSCAPS, not DDSCAPS2 */
};

struct sab_dd_rect {
  int32_t left, top, right, bottom;
};

struct sab_dd_bltfx {
  uint32_t dwSize;
  uint32_t dwDDFX;
  uint32_t dwROP;
  uint32_t dwDDROP;
  uint32_t dwRotationAngle;
  uint32_t dwZBufferOpCode;
  uint32_t dwZBufferLow;
  uint32_t dwZBufferHigh;
  uint32_t dwZBufferBaseDest;
  uint32_t dwZDestConstBitDepth;
  uint32_t dwZDestConst;
  uint32_t dwZSrcConstBitDepth;
  uint32_t dwZSrcConst;
  uint32_t dwAlphaEdgeBlendBitDepth;
  uint32_t dwAlphaEdgeBlend;
  uint32_t dwReserved;
  uint32_t dwAlphaDestConstBitDepth;
  uint32_t dwAlphaDestConst;
  uint32_t dwAlphaSrcConstBitDepth;
  uint32_t dwAlphaSrcConst;
  uint32_t dwFillColor;
  struct sab_dd_colorkey ddckDestColorkey;
  struct sab_dd_colorkey ddckSrcColorkey;
};

struct sab_dd_caps { /* DDCAPS_DX7 */
  uint32_t dwSize;
  uint32_t dwCaps;
  uint32_t dwCaps2;
  uint32_t dwCKeyCaps;
  uint32_t dwFXCaps;
  uint32_t dwFXAlphaCaps;
  uint32_t dwPalCaps;
  uint32_t dwSVCaps;
  uint32_t dwAlphaBltConstBitDepths;
  uint32_t dwAlphaBltPixelBitDepths;
  uint32_t dwAlphaBltSurfaceBitDepths;
  uint32_t dwAlphaOverlayConstBitDepths;
  uint32_t dwAlphaOverlayPixelBitDepths;
  uint32_t dwAlphaOverlaySurfaceBitDepths;
  uint32_t dwZBufferBitDepths;
  uint32_t dwVidMemTotal;
  uint32_t dwVidMemFree;
  uint32_t dwMaxVisibleOverlays;
  uint32_t dwCurrVisibleOverlays;
  uint32_t dwNumFourCCCodes;
  uint32_t dwAlignBoundarySrc;
  uint32_t dwAlignSizeSrc;
  uint32_t dwAlignBoundaryDest;
  uint32_t dwAlignSizeDest;
  uint32_t dwAlignStrideAlign;
  uint32_t dwRops[8];
  uint32_t ddsOldCaps;
  uint32_t dwMinOverlayStretch;
  uint32_t dwMaxOverlayStretch;
  uint32_t dwMinLiveVideoStretch;
  uint32_t dwMaxLiveVideoStretch;
  uint32_t dwMinHwCodecStretch;
  uint32_t dwMaxHwCodecStretch;
  uint32_t dwReserved1;
  uint32_t dwReserved2;
  uint32_t dwReserved3;
  uint32_t dwSVBCaps;
  uint32_t dwSVBCKeyCaps;
  uint32_t dwSVBFXCaps;
  uint32_t dwSVBRops[8];
  uint32_t dwVSBCaps;
  uint32_t dwVSBCKeyCaps;
  uint32_t dwVSBFXCaps;
  uint32_t dwVSBRops[8];
  uint32_t dwSSBCaps;
  uint32_t dwSSBCKeyCaps;
  uint32_t dwSSBFXCaps;
  uint32_t dwSSBRops[8];
  uint32_t dwMaxVideoPorts;
  uint32_t dwCurrVideoPorts;
  uint32_t dwSVBCaps2;
  uint32_t dwNLVBCaps;
  uint32_t dwNLVBCaps2;
  uint32_t dwNLVBCKeyCaps;
  uint32_t dwNLVBFXCaps;
  uint32_t dwNLVBRops[8];
  struct sab_dd_caps2 ddsCaps;
};

struct sab_dd_deviceidentifier2 {
  char szDriver[512];
  char szDescription[512];
  uint64_t liDriverVersion;
  uint32_t dwVendorId;
  uint32_t dwDeviceId;
  uint32_t dwSubSysId;
  uint32_t dwRevision;
  uint8_t guidDeviceIdentifier[16];
  uint32_t dwWHQLLevel;
};

struct sab_dd_gammaramp {
  uint16_t red[256];
  uint16_t green[256];
  uint16_t blue[256];
};

struct sab_dd_paletteentry {
  uint8_t peRed, peGreen, peBlue, peFlags;
};
#pragma pack(pop)

/* ── IIDs (16 raw bytes, guest byte order) ────────────────────────────── */
struct sab_dd_iid {
  uint8_t b[16];
};

extern const struct sab_dd_iid SAB_IID_IUnknown;
extern const struct sab_dd_iid SAB_IID_IDirectDraw7;
extern const struct sab_dd_iid SAB_IID_IDirectDrawSurface7;
extern const struct sab_dd_iid SAB_IID_IDirectDrawSurface;
extern const struct sab_dd_iid SAB_IID_IDirectDrawPalette;
extern const struct sab_dd_iid SAB_IID_IDirectDrawClipper;
extern const struct sab_dd_iid SAB_IID_IDirectDrawGammaControl;
extern const struct sab_dd_iid SAB_IID_IDirect3D7;
extern const struct sab_dd_iid SAB_IID_IDirect3DTexture2;

bool sab_dd_iid_equal(uint32_t riid_va, const struct sab_dd_iid* iid);

/* ── Method tables ────────────────────────────────────────────────────── */
enum sab_ddraw7_method {
  SAB_DD7_QUERYINTERFACE = 0,
  SAB_DD7_ADDREF,
  SAB_DD7_RELEASE,
  SAB_DD7_COMPACT,
  SAB_DD7_CREATECLIPPER,
  SAB_DD7_CREATEPALETTE,
  SAB_DD7_CREATESURFACE,
  SAB_DD7_DUPLICATESURFACE,
  SAB_DD7_ENUMDISPLAYMODES,
  SAB_DD7_ENUMSURFACES,
  SAB_DD7_FLIPTOGDISURFACE,
  SAB_DD7_GETCAPS,
  SAB_DD7_GETDISPLAYMODE,
  SAB_DD7_GETFOURCCCODES,
  SAB_DD7_GETGDISURFACE,
  SAB_DD7_GETMONITORFREQUENCY,
  SAB_DD7_GETSCANLINE,
  SAB_DD7_GETVERTICALBLANKSTATUS,
  SAB_DD7_INITIALIZE,
  SAB_DD7_RESTOREDISPLAYMODE,
  SAB_DD7_SETCOOPERATIVELEVEL,
  SAB_DD7_SETDISPLAYMODE,
  SAB_DD7_WAITFORVERTICALBLANK,
  SAB_DD7_GETAVAILABLEVIDMEM,
  SAB_DD7_GETSURFACEFROMDC,
  SAB_DD7_RESTOREALLSURFACES,
  SAB_DD7_TESTCOOPERATIVELEVEL,
  SAB_DD7_GETDEVICEIDENTIFIER,
  SAB_DD7_STARTMODETEST,
  SAB_DD7_EVALUATEMODE,
  SAB_DD7_METHOD_COUNT
};

enum sab_surface7_method {
  SAB_S7_QUERYINTERFACE = 0,
  SAB_S7_ADDREF,
  SAB_S7_RELEASE,
  SAB_S7_ADDATTACHEDSURFACE,
  SAB_S7_ADDOVERLAYDIRTYRECT,
  SAB_S7_BLT,
  SAB_S7_BLTBATCH,
  SAB_S7_BLTFAST,
  SAB_S7_DELETEATTACHEDSURFACE,
  SAB_S7_ENUMATTACHEDSURFACES,
  SAB_S7_ENUMOVERLAYZORDERS,
  SAB_S7_FLIP,
  SAB_S7_GETATTACHEDSURFACE,
  SAB_S7_GETBLTSTATUS,
  SAB_S7_GETCAPS,
  SAB_S7_GETCLIPPER,
  SAB_S7_GETCOLORKEY,
  SAB_S7_GETDC,
  SAB_S7_GETFLIPSTATUS,
  SAB_S7_GETOVERLAYPOSITION,
  SAB_S7_GETPALETTE,
  SAB_S7_GETPIXELFORMAT,
  SAB_S7_GETSURFACEDESC,
  SAB_S7_INITIALIZE,
  SAB_S7_ISLOST,
  SAB_S7_LOCK,
  SAB_S7_RELEASEDC,
  SAB_S7_RESTORE,
  SAB_S7_SETCLIPPER,
  SAB_S7_SETCOLORKEY,
  SAB_S7_SETOVERLAYPOSITION,
  SAB_S7_SETPALETTE,
  SAB_S7_UNLOCK,
  SAB_S7_UPDATEOVERLAY,
  SAB_S7_UPDATEOVERLAYDISPLAY,
  SAB_S7_UPDATEOVERLAYZORDER,
  SAB_S7_GETDDINTERFACE,
  SAB_S7_PAGELOCK,
  SAB_S7_PAGEUNLOCK,
  SAB_S7_SETSURFACEDESC,
  SAB_S7_SETPRIVATEDATA,
  SAB_S7_GETPRIVATEDATA,
  SAB_S7_FREEPRIVATEDATA,
  SAB_S7_GETUNIQUENESSVALUE,
  SAB_S7_CHANGEUNIQUENESSVALUE,
  SAB_S7_SETPRIORITY,
  SAB_S7_GETPRIORITY,
  SAB_S7_SETLOD,
  SAB_S7_GETLOD,
  SAB_S7_METHOD_COUNT
};

enum sab_surface1_method {
  SAB_S1_METHOD_COUNT = 36
};

enum sab_texture2_method {
  SAB_T2_QUERYINTERFACE = 0,
  SAB_T2_ADDREF,
  SAB_T2_RELEASE,
  SAB_T2_GETHANDLE,
  SAB_T2_PALETTECHANGED,
  SAB_T2_LOAD,
  SAB_T2_METHOD_COUNT
};

enum sab_palette_method {
  SAB_PAL_QUERYINTERFACE = 0,
  SAB_PAL_ADDREF,
  SAB_PAL_RELEASE,
  SAB_PAL_GETCAPS,
  SAB_PAL_GETENTRIES,
  SAB_PAL_INITIALIZE,
  SAB_PAL_SETENTRIES,
  SAB_PAL_METHOD_COUNT
};

enum sab_clipper_method {
  SAB_CLIP_QUERYINTERFACE = 0,
  SAB_CLIP_ADDREF,
  SAB_CLIP_RELEASE,
  SAB_CLIP_GETCLIPLIST,
  SAB_CLIP_GETHWND,
  SAB_CLIP_INITIALIZE,
  SAB_CLIP_ISCLIPLISTCHANGED,
  SAB_CLIP_SETCLIPLIST,
  SAB_CLIP_SETHWND,
  SAB_CLIP_METHOD_COUNT
};

enum sab_gamma_method {
  SAB_GAMMA_QUERYINTERFACE = 0,
  SAB_GAMMA_ADDREF,
  SAB_GAMMA_RELEASE,
  SAB_GAMMA_GETGAMMARAMP,
  SAB_GAMMA_SETGAMMARAMP,
  SAB_GAMMA_METHOD_COUNT
};

/* ── Host-side surface wrapper ────────────────────────────────────────── */
struct sab_ddraw_surface {
  struct sab_surface pub; /* must be first: gfx.h hands this pointer out */
  int refs;
  bool owns_pixels;
  bool dead;
  uint32_t pixel_guest_va;
  uint32_t requested_caps;
  uint32_t mip_levels;
  uint32_t obj7;   /* IDirectDrawSurface7 interface object */
  uint32_t obj1;   /* IDirectDrawSurface (v1) alias object */
  uint32_t objtex; /* IDirect3DTexture2 alias object */
  uint32_t objgamma;
  uint32_t palette_obj;
  uint32_t clipper_obj;
  uint32_t gl_tex_w, gl_tex_h;
  struct sab_surface* gl_fbo_depth;
  uint32_t dc_handle;
  int dc_refs;
  bool has_palette;
  uint32_t palette_argb[256];
  struct sab_ddraw_surface* chain_parent; /* back buffer -> primary */
  struct sab_ddraw_surface* own_back;     /* reference held on back buffer */
  struct sab_ddraw_surface* own_z;        /* reference held on depth buffer */
  struct sab_ddraw_surface* pixel_owner;  /* DuplicateSurface shares its pixels */
  struct sab_ddraw_surface* next;
};

/* ddraw_surface.c */
struct sab_ddraw_surface* sab_ddraw_surface_from_this(uint32_t iface_va);
uint32_t sab_ddraw_create_surface(uint32_t desc_va, uint32_t* out_va);
uint32_t sab_ddraw_duplicate_surface(uint32_t src_va, uint32_t* out_va);
uint32_t sab_ddraw_gdi_surface(void);
uint32_t sab_ddraw_surface_from_dc(uint32_t dc, uint32_t out_va);
void sab_ddraw_delete_all_surfaces(void);
int sab_ddraw_surface_attach(struct sab_ddraw_surface* target, struct sab_ddraw_surface* attached);
uint32_t sab_ddraw_surface_depth(const struct sab_ddraw_surface* s);
void sab_ddraw_surface_sync_cpu(struct sab_surface* s);
void sab_ddraw_surface_sync_any(struct sab_surface* s);

/* ddraw_com.c */
struct sab_com_method;
uint32_t sab_ddraw_vtable(const struct sab_com_method* methods, size_t count, uint32_t* cache);
uint32_t sab_ddraw_object_new(uint32_t vtable, uint32_t extra_bytes);
uint32_t sab_ddraw_gamma_new(void);

/* ddraw_palette.c */
uint32_t sab_ddraw_create_clipper(uint32_t flags, uint32_t* out_va);
uint32_t sab_ddraw_create_palette(uint32_t flags, uint32_t entries_va, uint32_t* out_va);
void sab_ddraw_palette_entries(uint32_t palette_obj, uint32_t out_argb[256], bool* valid);

/* ddraw_gl.c */
void sab_ddraw_gl_present(struct sab_surface* s);
void sab_ddraw_gl_upload(struct sab_surface* s);
void sab_ddraw_gl_download(struct sab_surface* s);
void sab_ddraw_gl_bind_target(struct sab_surface* s);
void sab_ddraw_gl_destroy_surface(struct sab_surface* s);
bool sab_ddraw_gl_alive(void);

/* ddraw_convert.c (pure, unit-tested without GL) */
uint32_t sab_dd_pixel_bytes(enum sab_pixel_format format);
void sab_dd_pixel_to_rgba(uint32_t pixel, enum sab_pixel_format format,
                          const uint32_t* palette_argb, uint8_t out[4]);
uint32_t sab_dd_rgba_to_pixel(const uint8_t in[4], enum sab_pixel_format format,
                              const uint32_t* palette_argb);
void sab_dd_convert_to_rgba(const void* src, uint32_t pitch, uint32_t width,
                            uint32_t height, enum sab_pixel_format format,
                            bool has_color_key, uint32_t color_key,
                            const uint32_t* palette_argb, uint8_t* dst);
void sab_dd_convert_from_rgba(const uint8_t* src, uint32_t width, uint32_t height,
                              enum sab_pixel_format format,
                              const uint32_t* palette_argb, void* dst, uint32_t pitch);
enum sab_pixel_format sab_dd_format_from_ddpf(const struct sab_dd_pixelformat* ddpf);
bool sab_dd_format_to_ddpf(enum sab_pixel_format format, uint32_t flags,
                           struct sab_dd_pixelformat* ddpf);
void sab_dd_default_palette(uint32_t out_argb[256]);

/* Proposed gfx.h addition (see CONTRACT_REQUESTS.md): maps an HDC returned by
 * IDirectDrawSurface7::GetDC to its surface, or NULL. */
struct sab_surface* sab_surface_from_dc(uint32_t dc);

/* ddraw.c */
uint32_t sab_ddraw_display_width(void);
uint32_t sab_ddraw_display_height(void);
uint32_t sab_ddraw_display_bpp(void);
uint32_t sab_ddraw_primary_va(void);
uint32_t sab_ddraw_enum_surfaces(uint32_t flags, uint32_t desc_va, uint32_t ctx,
                                uint32_t cb);

#endif
