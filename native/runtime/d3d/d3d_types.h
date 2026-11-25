/* Direct3D 7 guest-visible layouts and constants.
 *
 * The game is a 32-bit MSVC 6 program, so every structure the guest passes
 * to (or receives from) the device has to keep the Win32 x86 layout.  These
 * copies are deliberately self-contained: the host build does not include
 * the Windows Direct3D headers, and no structure below contains a host
 * pointer.  Textures and vertex data are referenced by guest VA (uint32_t).
 *
 * Values are the public Direct3D 7 SDK ABI (d3d.h/d3dtypes.h/d3dcaps.h).
 */
#ifndef SAB_D3D_TYPES_H
#define SAB_D3D_TYPES_H

#include <stddef.h>
#include <stdint.h>

/* ── HRESULTs used by the Direct3D 7 API ───────────────────────────────── */
#define D3D_OK 0
#define SAB_E_NOINTERFACE 0x80004002u
#define SAB_E_INVALIDARG 0x80070057u
#define SAB_E_OUTOFMEMORY 0x8007000Eu
#define SAB_E_FAIL 0x80004005u
/* D3D7 reports invalid parameters through the DirectDraw facility. */
#define D3DERR_INVALIDPARAMS 0x8876008Cu /* MAKE_HRESULT(1, 0x876, 140) */
#define D3DERR_INVALID_DEVICE 0x887602C1u /* MAKE_DDHRESULT(705) */
#define D3DERR_INVALIDPRIMITIVETYPE 0x887602E0u /* MAKE_DDHRESULT(736) */
#define D3DERR_INVALIDVERTEXTYPE 0x887602E1u    /* MAKE_DDHRESULT(737) */
#define D3DERR_TEXTURE_BADSIZE 0x887602E2u      /* MAKE_DDHRESULT(738) */

#define SAB_MAKE_D3DCOLOR(r, g, b, a)                                        \
  ((uint32_t)(((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) |               \
              ((uint32_t)(g) << 8) | (uint32_t)(b)))

/* ── GUID ──────────────────────────────────────────────────────────────── */
struct d3d_guid {
  uint32_t data1;
  uint16_t data2;
  uint16_t data3;
  uint8_t data4[8];
};
_Static_assert(sizeof(struct d3d_guid) == 16, "GUID layout");

#define SAB_GUID_INIT(a, b, c, d0, d1, d2, d3, d4, d5, d6, d7)              \
  { (a), (b), (c), {(d0), (d1), (d2), (d3), (d4), (d5), (d6), (d7)} }

static const struct d3d_guid IID_IDirect3D7 = SAB_GUID_INIT(
    0xF5049E77u, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8);
static const struct d3d_guid IID_IDirect3DDevice7 = SAB_GUID_INIT(
    0xF5049E79u, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8);
static const struct d3d_guid IID_IDirect3DVertexBuffer7 = SAB_GUID_INIT(
    0xF5049E7Du, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8);
static const struct d3d_guid IID_IDirect3DHALDevice = SAB_GUID_INIT(
    0x84E63DE0u, 0x46AA, 0x11CF, 0x81, 0x6F, 0x00, 0x00, 0xC0, 0x20, 0x15, 0x6E);
static const struct d3d_guid IID_IDirect3DTnLHalDevice = SAB_GUID_INIT(
    0xF5049E78u, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8);
static const struct d3d_guid IID_IDirect3DRGBDevice = SAB_GUID_INIT(
    0xA4665C60u, 0x2673, 0x11CF, 0xA3, 0x1A, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56);
static const struct d3d_guid IID_IDirect3DMMXDevice = SAB_GUID_INIT(
    0x881949A1u, 0xD6F3, 0x11D0, 0x89, 0xAB, 0x00, 0xA0, 0xC9, 0x05, 0x41, 0x29);

/* ── Math / presentation structures (32-bit guest layout) ──────────────── */
struct d3d_matrix_g {
  float m[16]; /* row-major, row-vector convention: v' = v * M */
};
_Static_assert(sizeof(struct d3d_matrix_g) == 64, "D3DMATRIX layout");

struct d3d_viewport7_g {
  uint32_t x, y, width, height;
  float min_z, max_z;
};
_Static_assert(sizeof(struct d3d_viewport7_g) == 24, "D3DVIEWPORT7 layout");

struct d3d_colorvalue_g {
  float r, g, b, a;
};
_Static_assert(sizeof(struct d3d_colorvalue_g) == 16, "D3DCOLORVALUE layout");

struct d3d_vector_g {
  float x, y, z;
};
_Static_assert(sizeof(struct d3d_vector_g) == 12, "D3DVECTOR layout");

struct d3d_material7_g {
  struct d3d_colorvalue_g diffuse;
  struct d3d_colorvalue_g ambient;
  struct d3d_colorvalue_g specular;
  struct d3d_colorvalue_g emissive;
  float power;
};
_Static_assert(sizeof(struct d3d_material7_g) == 68, "D3DMATERIAL7 layout");

enum d3d_light_type {
  D3DLIGHT_POINT = 1,
  D3DLIGHT_SPOT = 2,
  D3DLIGHT_DIRECTIONAL = 3,
  D3DLIGHT_PARALLELPOINT = 4,
  D3DLIGHT_GLSPOT = 5,
};

struct d3d_light7_g {
  uint32_t type;
  struct d3d_colorvalue_g diffuse;
  struct d3d_colorvalue_g specular;
  struct d3d_colorvalue_g ambient;
  struct d3d_vector_g position;
  struct d3d_vector_g direction;
  float range;
  float falloff;
  float attenuation0;
  float attenuation1;
  float attenuation2;
  float theta;
  float phi;
};
_Static_assert(sizeof(struct d3d_light7_g) == 104, "D3DLIGHT7 layout");
_Static_assert(offsetof(struct d3d_light7_g, diffuse) == 4, "D3DLIGHT7.diffuse");
_Static_assert(offsetof(struct d3d_light7_g, position) == 52, "D3DLIGHT7.position");
_Static_assert(offsetof(struct d3d_light7_g, range) == 76, "D3DLIGHT7.range");

struct d3d_rect_g {
  int32_t left, top, right, bottom;
};
_Static_assert(sizeof(struct d3d_rect_g) == 16, "D3DRECT layout");

struct d3d_clipstatus_g {
  uint32_t flags;
  uint32_t status;
  float min_x, max_x, min_y, max_y, min_z, max_z;
};
_Static_assert(sizeof(struct d3d_clipstatus_g) == 32, "D3DCLIPSTATUS layout");

/* ── Caps structures ───────────────────────────────────────────────────── */
struct d3d_primcaps_g {
  uint32_t size;
  uint32_t misc_caps;
  uint32_t raster_caps;
  uint32_t zcmp_caps;
  uint32_t src_blend_caps;
  uint32_t dest_blend_caps;
  uint32_t alpha_cmp_caps;
  uint32_t shade_caps;
  uint32_t texture_caps;
  uint32_t texture_filter_caps;
  uint32_t texture_blend_caps;
  uint32_t texture_address_caps;
  uint32_t stipple_width;
  uint32_t stipple_height;
};
_Static_assert(sizeof(struct d3d_primcaps_g) == 56, "D3DPRIMCAPS layout");

struct d3d_devicedesc7_g {
  uint32_t dev_caps;
  struct d3d_primcaps_g line_caps;
  struct d3d_primcaps_g tri_caps;
  uint32_t device_render_bit_depth;
  uint32_t device_zbuffer_bit_depth;
  uint32_t min_texture_width, min_texture_height;
  uint32_t max_texture_width, max_texture_height;
  uint32_t max_texture_repeat;
  uint32_t max_texture_aspect_ratio;
  uint32_t max_anisotropy;
  float guard_band_left, guard_band_top, guard_band_right, guard_band_bottom;
  float extents_adjust;
  uint32_t stencil_caps;
  uint32_t fvf_caps;
  uint32_t texture_op_caps;
  uint16_t max_texture_blend_stages;
  uint16_t max_simultaneous_textures;
  uint32_t max_active_lights;
  float max_vertex_w;
  struct d3d_guid device_guid;
  uint16_t max_user_clip_planes;
  uint16_t max_vertex_blend_matrices;
  uint32_t vertex_processing_caps;
  uint32_t reserved1, reserved2, reserved3, reserved4;
};
_Static_assert(sizeof(struct d3d_devicedesc7_g) == 236, "D3DDEVICEDESC7 layout");
_Static_assert(offsetof(struct d3d_devicedesc7_g, device_guid) == 196,
               "D3DDEVICEDESC7.deviceGUID");

struct d3d_vertexbufferdesc_g {
  uint32_t size;
  uint32_t caps;
  uint32_t fvf;
  uint32_t num_vertices;
};
_Static_assert(sizeof(struct d3d_vertexbufferdesc_g) == 16,
               "D3DVERTEXBUFFERDESC layout");

struct d3d_dp_ptrstride_g {
  uint32_t data; /* guest VA */
  uint32_t stride;
};
_Static_assert(sizeof(struct d3d_dp_ptrstride_g) == 8, "D3DDP_PTRSTRIDE layout");

struct d3d_drawprimstrided_g {
  struct d3d_dp_ptrstride_g position;
  struct d3d_dp_ptrstride_g normal;
  struct d3d_dp_ptrstride_g diffuse;
  struct d3d_dp_ptrstride_g specular;
  struct d3d_dp_ptrstride_g texcoord[8];
};
_Static_assert(sizeof(struct d3d_drawprimstrided_g) == 96,
               "D3DDRAWPRIMITIVESTRIDEDDATA layout");

struct d3d_pixelformat_g {
  uint32_t size;
  uint32_t flags;
  uint32_t fourcc;
  uint32_t bit_count;
  uint32_t r_mask, g_mask, b_mask, a_mask;
};
_Static_assert(sizeof(struct d3d_pixelformat_g) == 32, "DDPIXELFORMAT layout");

/* ── Direct3D 7 enumerations and flags ─────────────────────────────────── */
enum {
  D3DPT_POINTLIST = 1,
  D3DPT_LINELIST = 2,
  D3DPT_LINESTRIP = 3,
  D3DPT_TRIANGLELIST = 4,
  D3DPT_TRIANGLESTRIP = 5,
  D3DPT_TRIANGLEFAN = 6,
};

enum {
  D3DTRANSFORMSTATE_WORLD = 1,
  D3DTRANSFORMSTATE_VIEW = 2,
  D3DTRANSFORMSTATE_PROJECTION = 3,
  D3DTRANSFORMSTATE_WORLD1 = 4,
  D3DTRANSFORMSTATE_WORLD2 = 5,
  D3DTRANSFORMSTATE_WORLD3 = 6,
  D3DTRANSFORMSTATE_TEXTURE0 = 16,
  D3DTRANSFORMSTATE_TEXTURE1 = 17,
  D3DTRANSFORMSTATE_TEXTURE2 = 18,
  D3DTRANSFORMSTATE_TEXTURE3 = 19,
  D3DTRANSFORMSTATE_TEXTURE4 = 20,
  D3DTRANSFORMSTATE_TEXTURE5 = 21,
  D3DTRANSFORMSTATE_TEXTURE6 = 22,
  D3DTRANSFORMSTATE_TEXTURE7 = 23,
};

enum {
  D3DRS_ZENABLE = 7,
  D3DRS_FILLMODE = 8,
  D3DRS_SHADEMODE = 9,
  D3DRS_ZWRITEENABLE = 14,
  D3DRS_ALPHATESTENABLE = 15,
  D3DRS_LASTPIXEL = 16,
  D3DRS_SRCBLEND = 19,
  D3DRS_DESTBLEND = 20,
  D3DRS_CULLMODE = 22,
  D3DRS_ZFUNC = 23,
  D3DRS_ALPHAREF = 24,
  D3DRS_ALPHAFUNC = 25,
  D3DRS_DITHERENABLE = 26,
  D3DRS_ALPHABLENDENABLE = 27,
  D3DRS_FOGENABLE = 28,
  D3DRS_SPECULARENABLE = 29,
  D3DRS_FOGCOLOR = 34,
  D3DRS_FOGTABLEMODE = 35,
  D3DRS_FOGTABLESTART = 36,
  D3DRS_FOGTABLEEND = 37,
  D3DRS_FOGTABLEDENSITY = 38,
  D3DRS_FOGSTART = 36,
  D3DRS_FOGEND = 37,
  D3DRS_FOGDENSITY = 38,
  D3DRS_EDGEANTIALIAS = 40,
  D3DRS_COLORKEYENABLE = 41,
  D3DRS_BORDERCOLOR = 43,
  D3DRS_TEXTUREADDRESSU = 44,
  D3DRS_TEXTUREADDRESSV = 45,
  D3DRS_MIPMAPLODBIAS = 46,
  D3DRS_ZBIAS = 47,
  D3DRS_RANGEFOGENABLE = 48,
  D3DRS_STENCILENABLE = 52,
  D3DRS_STENCILFAIL = 53,
  D3DRS_STENCILZFAIL = 54,
  D3DRS_STENCILPASS = 55,
  D3DRS_STENCILFUNC = 56,
  D3DRS_STENCILREF = 57,
  D3DRS_STENCILMASK = 58,
  D3DRS_STENCILWRITEMASK = 59,
  D3DRS_TEXTUREFACTOR = 60,
  D3DRS_WRAP0 = 128,
  D3DRS_WRAP7 = 135,
  D3DRS_CLIPPING = 136,
  D3DRS_LIGHTING = 137,
  D3DRS_EXTENTS = 138,
  D3DRS_AMBIENT = 139,
  D3DRS_FOGVERTEXMODE = 140,
  D3DRS_COLORVERTEX = 141,
  D3DRS_LOCALVIEWER = 142,
  D3DRS_NORMALIZENORMALS = 143,
  D3DRS_COLORKEYBLENDENABLE = 144,
  D3DRS_DIFFUSEMATERIALSOURCE = 145,
  D3DRS_SPECULARMATERIALSOURCE = 146,
  D3DRS_AMBIENTMATERIALSOURCE = 147,
  D3DRS_EMISSIVEMATERIALSOURCE = 148,
  D3DRS_VERTEXBLEND = 151,
  D3DRS_CLIPPLANEENABLE = 152,
};

#define D3DRS_MAX 256

enum {
  D3DTSS_COLOROP = 1,
  D3DTSS_COLORARG1 = 2,
  D3DTSS_COLORARG2 = 3,
  D3DTSS_ALPHAOP = 4,
  D3DTSS_ALPHAARG1 = 5,
  D3DTSS_ALPHAARG2 = 6,
  D3DTSS_BUMPENVMAT00 = 7,
  D3DTSS_BUMPENVMAT01 = 8,
  D3DTSS_BUMPENVMAT10 = 9,
  D3DTSS_BUMPENVMAT11 = 10,
  D3DTSS_TEXCOORDINDEX = 11,
  D3DTSS_ADDRESS = 12,
  D3DTSS_ADDRESSU = 13,
  D3DTSS_ADDRESSV = 14,
  D3DTSS_BORDERCOLOR = 15,
  D3DTSS_MAGFILTER = 16,
  D3DTSS_MINFILTER = 17,
  D3DTSS_MIPFILTER = 18,
  D3DTSS_MIPMAPLODBIAS = 19,
  D3DTSS_MAXMIPLEVEL = 20,
  D3DTSS_MAXANISOTROPY = 21,
  D3DTSS_BUMPENVLSCALE = 22,
  D3DTSS_BUMPENVLOFFSET = 23,
  D3DTSS_TEXTURETRANSFORMFLAGS = 24,
};
#define D3DTSS_MAX 32

enum {
  D3DTOP_DISABLE = 1,
  D3DTOP_SELECTARG1 = 2,
  D3DTOP_SELECTARG2 = 3,
  D3DTOP_MODULATE = 4,
  D3DTOP_MODULATE2X = 5,
  D3DTOP_MODULATE4X = 6,
  D3DTOP_ADD = 7,
  D3DTOP_ADDSIGNED = 8,
  D3DTOP_ADDSIGNED2X = 9,
  D3DTOP_SUBTRACT = 10,
  D3DTOP_ADDSMOOTH = 11,
  D3DTOP_BLENDDIFFUSEALPHA = 12,
  D3DTOP_BLENDTEXTUREALPHA = 13,
  D3DTOP_BLENDFACTORALPHA = 14,
  D3DTOP_BLENDTEXTUREALPHAPM = 15,
  D3DTOP_BLENDCURRENTALPHA = 16,
  D3DTOP_PREMODULATE = 17,
  D3DTOP_MODULATEALPHA_ADDCOLOR = 18,
  D3DTOP_MODULATECOLOR_ADDALPHA = 19,
  D3DTOP_MODULATEINVALPHA_ADDCOLOR = 20,
  D3DTOP_MODULATEINVCOLOR_ADDALPHA = 21,
  D3DTOP_BUMPENVMAP = 22,
  D3DTOP_BUMPENVMAPLUMINANCE = 23,
  D3DTOP_DOTPRODUCT3 = 24,
};

enum {
  D3DTA_SELECTMASK = 0x0000000F,
  D3DTA_DIFFUSE = 0x00000000,
  D3DTA_CURRENT = 0x00000001,
  D3DTA_TEXTURE = 0x00000002,
  D3DTA_TFACTOR = 0x00000003,
  D3DTA_SPECULAR = 0x00000004,
  D3DTA_COMPLEMENT = 0x00000010,
  D3DTA_ALPHAREPLICATE = 0x00000020,
};

enum {
  D3DTSS_TCI_PASSTHRU = 0x00000000,
  D3DTSS_TCI_CAMERASPACENORMAL = 0x00010000,
  D3DTSS_TCI_CAMERASPACEPOSITION = 0x00020000,
  D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR = 0x00030000,
  D3DTSS_TCI_MASK = 0x000F0000,
};

enum {
  D3DTADDRESS_WRAP = 1,
  D3DTADDRESS_MIRROR = 2,
  D3DTADDRESS_CLAMP = 3,
  D3DTADDRESS_BORDER = 4,
};

enum {
  D3DTEXF_NONE = 0,
  D3DTEXF_POINT = 1,
  D3DTEXF_LINEAR = 2,
  D3DTEXF_ANISOTROPIC = 3,
};

enum {
  D3DTTFF_DISABLE = 0,
  D3DTTFF_COUNT1 = 1,
  D3DTTFF_COUNT2 = 2,
  D3DTTFF_COUNT3 = 3,
  D3DTTFF_COUNT4 = 4,
  D3DTTFF_PROJECTED = 256,
};
#define D3DTTFF_COUNTMASK 7

enum {
  D3DBLEND_ZERO = 1,
  D3DBLEND_ONE = 2,
  D3DBLEND_SRCCOLOR = 3,
  D3DBLEND_INVSRCCOLOR = 4,
  D3DBLEND_SRCALPHA = 5,
  D3DBLEND_INVSRCALPHA = 6,
  D3DBLEND_DESTALPHA = 7,
  D3DBLEND_INVDESTALPHA = 8,
  D3DBLEND_DESTCOLOR = 9,
  D3DBLEND_INVDESTCOLOR = 10,
  D3DBLEND_SRCALPHASAT = 11,
  D3DBLEND_BOTHSRCALPHA = 12,
  D3DBLEND_BOTHINVSRCALPHA = 13,
};

enum {
  D3DCMP_NEVER = 1,
  D3DCMP_LESS = 2,
  D3DCMP_EQUAL = 3,
  D3DCMP_LESSEQUAL = 4,
  D3DCMP_GREATER = 5,
  D3DCMP_NOTEQUAL = 6,
  D3DCMP_GREATEREQUAL = 7,
  D3DCMP_ALWAYS = 8,
};

enum {
  D3DSTENCILOP_KEEP = 1,
  D3DSTENCILOP_ZERO = 2,
  D3DSTENCILOP_REPLACE = 3,
  D3DSTENCILOP_INCRSAT = 4,
  D3DSTENCILOP_DECRSAT = 5,
  D3DSTENCILOP_INVERT = 6,
  D3DSTENCILOP_INCR = 7,
  D3DSTENCILOP_DECR = 8,
};

enum {
  D3DCULL_NONE = 1,
  D3DCULL_CW = 2,
  D3DCULL_CCW = 3,
};

enum {
  D3DFILL_POINT = 1,
  D3DFILL_WIREFRAME = 2,
  D3DFILL_SOLID = 3,
};

enum {
  D3DSHADE_FLAT = 1,
  D3DSHADE_GOURAUD = 2,
};

enum {
  D3DFOG_NONE = 0,
  D3DFOG_EXP = 1,
  D3DFOG_EXP2 = 2,
  D3DFOG_LINEAR = 3,
};

enum {
  D3DZB_FALSE = 0,
  D3DZB_TRUE = 1,
  D3DZB_USEW = 2,
};

enum {
  D3DMCS_MATERIAL = 0,
  D3DMCS_COLOR1 = 1,
  D3DMCS_COLOR2 = 2,
};

enum {
  D3DVBF_DISABLE = 0,
  D3DVBF_1WEIGHTS = 1,
  D3DVBF_2WEIGHTS = 2,
  D3DVBF_3WEIGHTS = 3,
  D3DVBF_TWEENING = 255,
  D3DVBF_0WEIGHTS = 256,
};

#define D3DCLEAR_TARGET 0x00000001u
#define D3DCLEAR_ZBUFFER 0x00000002u
#define D3DCLEAR_STENCIL 0x00000004u

#define D3DVOP_TRANSFORM (1u << 0)
#define D3DVOP_LIGHT (1u << 10)
#define D3DVOP_CLIP (1u << 2)
#define D3DVOP_EXTENTS (1u << 3)

#define D3DVBCAPS_SYSTEMMEMORY 0x00000800u
#define D3DVBCAPS_WRITEONLY 0x00010000u
#define D3DVBCAPS_OPTIMIZED 0x80000000u
#define D3DVBCAPS_DONOTCLIP 0x00000001u

#define D3DMAXNUMVERTICES ((1u << 16) - 1)

/* FVF flags */
#define D3DFVF_RESERVED0 0x001u
#define D3DFVF_POSITION_MASK 0x00Eu
#define D3DFVF_XYZ 0x002u
#define D3DFVF_XYZRHW 0x004u
#define D3DFVF_XYZB1 0x006u
#define D3DFVF_XYZB2 0x008u
#define D3DFVF_XYZB3 0x00Au
#define D3DFVF_XYZB4 0x00Cu
#define D3DFVF_XYZB5 0x00Eu
#define D3DFVF_NORMAL 0x010u
#define D3DFVF_RESERVED1 0x020u
#define D3DFVF_DIFFUSE 0x040u
#define D3DFVF_SPECULAR 0x080u
#define D3DFVF_TEXCOUNT_MASK 0xF00u
#define D3DFVF_TEXCOUNT_SHIFT 8
#define D3DFVF_TEX0 0x000u
#define D3DFVF_TEX1 0x100u
#define D3DFVF_TEX2 0x200u
#define D3DFVF_TEX3 0x300u
#define D3DFVF_TEX4 0x400u
#define D3DFVF_TEX5 0x500u
#define D3DFVF_TEX6 0x600u
#define D3DFVF_TEX7 0x700u
#define D3DFVF_TEX8 0x800u
#define D3DFVF_RESERVED2 0xF000u
#define D3DFVF_VERTEX (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)
#define D3DFVF_LVERTEX \
  (D3DFVF_XYZ | D3DFVF_RESERVED1 | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | \
   D3DFVF_TEX1)
#define D3DFVF_TLVERTEX \
  (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1)

#define D3DFVF_TEXTUREFORMAT2 0
#define D3DFVF_TEXTUREFORMAT1 3
#define D3DFVF_TEXTUREFORMAT3 1
#define D3DFVF_TEXTUREFORMAT4 2

/* Device caps */
#define D3DDEVCAPS_FLOATTLVERTEX 0x00000001u
#define D3DDEVCAPS_EXECUTESYSTEMMEMORY 0x00000010u
#define D3DDEVCAPS_EXECUTEVIDEOMEMORY 0x00000020u
#define D3DDEVCAPS_TLVERTEXSYSTEMMEMORY 0x00000040u
#define D3DDEVCAPS_TLVERTEXVIDEOMEMORY 0x00000080u
#define D3DDEVCAPS_TEXTURESYSTEMMEMORY 0x00000100u
#define D3DDEVCAPS_TEXTUREVIDEOMEMORY 0x00000200u
#define D3DDEVCAPS_DRAWPRIMTLVERTEX 0x00000400u
#define D3DDEVCAPS_CANRENDERAFTERFLIP 0x00000800u
#define D3DDEVCAPS_TEXTURENONLOCALVIDMEM 0x00001000u
#define D3DDEVCAPS_DRAWPRIMITIVES2 0x00002000u
#define D3DDEVCAPS_SEPARATETEXTUREMEMORIES 0x00004000u
#define D3DDEVCAPS_DRAWPRIMITIVES2EX 0x00008000u
#define D3DDEVCAPS_HWTRANSFORMANDLIGHT 0x00010000u
#define D3DDEVCAPS_CANBLTSYSTONONLOCAL 0x00020000u
#define D3DDEVCAPS_HWRASTERIZATION 0x00080000u

/* Primitive caps */
#define D3DPMISCCAPS_MASKPLANES 0x00000001u
#define D3DPMISCCAPS_MASKZ 0x00000002u
#define D3DPMISCCAPS_CONFORMANT 0x00000008u
#define D3DPMISCCAPS_CULLNONE 0x00000010u
#define D3DPMISCCAPS_CULLCW 0x00000020u
#define D3DPMISCCAPS_CULLCCW 0x00000040u

#define D3DPRASTERCAPS_DITHER 0x00000001u
#define D3DPRASTERCAPS_ZTEST 0x00000010u
#define D3DPRASTERCAPS_SUBPIXEL 0x00000020u
#define D3DPRASTERCAPS_FOGVERTEX 0x00000080u
#define D3DPRASTERCAPS_FOGTABLE 0x00000100u
#define D3DPRASTERCAPS_MIPMAPLODBIAS 0x00002000u
#define D3DPRASTERCAPS_ZBIAS 0x00004000u
#define D3DPRASTERCAPS_FOGRANGE 0x00010000u
#define D3DPRASTERCAPS_ANISOTROPY 0x00020000u
#define D3DPRASTERCAPS_WFOG 0x00100000u
#define D3DPRASTERCAPS_ZFOG 0x00200000u

#define D3DPCMPCAPS_NEVER 0x00000001u
#define D3DPCMPCAPS_LESS 0x00000002u
#define D3DPCMPCAPS_EQUAL 0x00000004u
#define D3DPCMPCAPS_LESSEQUAL 0x00000008u
#define D3DPCMPCAPS_GREATER 0x00000010u
#define D3DPCMPCAPS_NOTEQUAL 0x00000020u
#define D3DPCMPCAPS_GREATEREQUAL 0x00000040u
#define D3DPCMPCAPS_ALWAYS 0x00000080u
#define D3DPCMPCAPS_ALL 0x000000FFu

#define D3DPBLENDCAPS_ZERO 0x00000001u
#define D3DPBLENDCAPS_ONE 0x00000002u
#define D3DPBLENDCAPS_SRCCOLOR 0x00000004u
#define D3DPBLENDCAPS_INVSRCCOLOR 0x00000008u
#define D3DPBLENDCAPS_SRCALPHA 0x00000010u
#define D3DPBLENDCAPS_INVSRCALPHA 0x00000020u
#define D3DPBLENDCAPS_DESTALPHA 0x00000040u
#define D3DPBLENDCAPS_INVDESTALPHA 0x00000080u
#define D3DPBLENDCAPS_DESTCOLOR 0x00000100u
#define D3DPBLENDCAPS_INVDESTCOLOR 0x00000200u
#define D3DPBLENDCAPS_SRCALPHASAT 0x00000400u
#define D3DPBLENDCAPS_ALL 0x000007FFu

#define D3DPSHADECAPS_COLORFLATRGB 0x00000002u
#define D3DPSHADECAPS_COLORGOURAUDRGB 0x00000008u
#define D3DPSHADECAPS_SPECULARFLATRGB 0x00000080u
#define D3DPSHADECAPS_SPECULARGOURAUDRGB 0x00000200u
#define D3DPSHADECAPS_ALPHAFLATBLEND 0x00001000u
#define D3DPSHADECAPS_ALPHAGOURAUDBLEND 0x00004000u
#define D3DPSHADECAPS_FOGFLAT 0x00040000u
#define D3DPSHADECAPS_FOGGOURAUD 0x00080000u

#define D3DPTEXTURECAPS_PERSPECTIVE 0x00000001u
#define D3DPTEXTURECAPS_ALPHA 0x00000004u
#define D3DPTEXTURECAPS_TRANSPARENCY 0x00000008u
#define D3DPTEXTURECAPS_BORDER 0x00000010u
#define D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE 0x00000040u
#define D3DPTEXTURECAPS_PROJECTED 0x00000400u

#define D3DPTFILTERCAPS_NEAREST 0x00000001u
#define D3DPTFILTERCAPS_LINEAR 0x00000002u
#define D3DPTFILTERCAPS_MIPNEAREST 0x00000004u
#define D3DPTFILTERCAPS_MIPLINEAR 0x00000008u
#define D3DPTFILTERCAPS_LINEARMIPNEAREST 0x00000010u
#define D3DPTFILTERCAPS_LINEARMIPLINEAR 0x00000020u
#define D3DPTFILTERCAPS_MINFPOINT 0x00000100u
#define D3DPTFILTERCAPS_MINFLINEAR 0x00000200u
#define D3DPTFILTERCAPS_MINFANISOTROPIC 0x00000400u
#define D3DPTFILTERCAPS_MIPFPOINT 0x00010000u
#define D3DPTFILTERCAPS_MIPFLINEAR 0x00020000u
#define D3DPTFILTERCAPS_MAGFPOINT 0x01000000u
#define D3DPTFILTERCAPS_MAGFLINEAR 0x02000000u
#define D3DPTFILTERCAPS_MAGFANISOTROPIC 0x04000000u

#define D3DTEXOPCAPS_DISABLE 0x00000001u
#define D3DTEXOPCAPS_SELECTARG1 0x00000002u
#define D3DTEXOPCAPS_SELECTARG2 0x00000004u
#define D3DTEXOPCAPS_MODULATE 0x00000008u
#define D3DTEXOPCAPS_MODULATE2X 0x00000010u
#define D3DTEXOPCAPS_MODULATE4X 0x00000020u
#define D3DTEXOPCAPS_ADD 0x00000040u
#define D3DTEXOPCAPS_ADDSIGNED 0x00000080u
#define D3DTEXOPCAPS_ADDSIGNED2X 0x00000100u
#define D3DTEXOPCAPS_SUBTRACT 0x00000200u
#define D3DTEXOPCAPS_ADDSMOOTH 0x00000400u
#define D3DTEXOPCAPS_BLENDDIFFUSEALPHA 0x00000800u
#define D3DTEXOPCAPS_BLENDTEXTUREALPHA 0x00001000u
#define D3DTEXOPCAPS_BLENDFACTORALPHA 0x00002000u
#define D3DTEXOPCAPS_BLENDTEXTUREALPHAPM 0x00004000u
#define D3DTEXOPCAPS_BLENDCURRENTALPHA 0x00008000u
#define D3DTEXOPCAPS_PREMODULATE 0x00010000u
#define D3DTEXOPCAPS_MODULATEALPHA_ADDCOLOR 0x00020000u
#define D3DTEXOPCAPS_MODULATECOLOR_ADDALPHA 0x00040000u
#define D3DTEXOPCAPS_MODULATEINVALPHA_ADDCOLOR 0x00080000u
#define D3DTEXOPCAPS_MODULATEINVCOLOR_ADDALPHA 0x00100000u
#define D3DTEXOPCAPS_BUMPENVMAP 0x00200000u
#define D3DTEXOPCAPS_BUMPENVMAPLUMINANCE 0x00400000u
#define D3DTEXOPCAPS_DOTPRODUCT3 0x00800000u

#define D3DTBLENDCAPS_ADD 0x00000040u
#define D3DTBLENDCAPS_MODULATE 0x00000002u
#define D3DTBLENDCAPS_MODULATEALPHA 0x00000004u
#define D3DTBLENDCAPS_MODULATEMASK 0x0000000Fu
#define D3DTBLENDCAPS_COPY 0x00000010u
#define D3DTBLENDCAPS_SUBTRACT 0x00000040u

#define D3DSTENCILCAPS_KEEP 0x00000001u
#define D3DSTENCILCAPS_ZERO 0x00000002u
#define D3DSTENCILCAPS_REPLACE 0x00000004u
#define D3DSTENCILCAPS_INCRSAT 0x00000008u
#define D3DSTENCILCAPS_DECRSAT 0x00000010u
#define D3DSTENCILCAPS_INVERT 0x00000020u
#define D3DSTENCILCAPS_INCR 0x00000040u
#define D3DSTENCILCAPS_DECR 0x00000080u
#define D3DSTENCILCAPS_ALL 0x000000FFu

#define D3DFVFCAPS_TEXCOORDCOUNTMASK 0x0000FFFFu
#define D3DVTXPCAPS_TEXGEN 0x00000001u
#define D3DVTXPCAPS_MATERIALSOURCE7 0x00000002u
#define D3DVTXPCAPS_VERTEXFOG 0x00000004u
#define D3DVTXPCAPS_DIRECTIONALLIGHTS 0x00000008u
#define D3DVTXPCAPS_POSITIONALLIGHTS 0x00000010u
#define D3DVTXPCAPS_LOCALVIEWER 0x00000020u

#define DDBD_16 0x00000400u
#define DDBD_24 0x00000200u
#define DDBD_32 0x00000100u

#define DDPF_ALPHAPIXELS 0x00000001u
#define DDPF_RGB 0x00000040u
#define DDPF_ZBUFFER 0x00000400u
#define DDPF_PALETTEINDEXED8 0x00000020u

#define D3DVIS_INSIDE_FRUSTUM 0u
#define D3DVIS_INTERSECT_FRUSTUM 1u
#define D3DVIS_OUTSIDE_FRUSTUM 2u
#define D3DVIS_MASK_FRUSTUM 3u
#define D3DVIS_MASK_LEFT (3u << 2)
#define D3DVIS_MASK_RIGHT (3u << 4)
#define D3DVIS_MASK_TOP (3u << 6)
#define D3DVIS_MASK_BOTTOM (3u << 8)
#define D3DVIS_MASK_NEAR (3u << 10)
#define D3DVIS_MASK_FAR (3u << 12)

#define D3DDEVINFOID_TEXTUREMANAGER 1u
#define D3DDEVINFOID_D3DTEXTUREMANAGER 2u
#define D3DDEVINFOID_TEXTURING 3u

#define D3DENUMRET_OK 1u
#define D3DENUMRET_CANCEL 0u

#define D3DMAXUSERCLIPPLANES 6u
#define D3DMAX_LIGHTS 8u
#define D3DMAX_TEXTURE_STAGES 8u
#define D3DMAX_TEXCOORDS 8u

/* FVF helpers */
#define D3DFVF_TEXCOORDSIZE1(i) (D3DFVF_TEXTUREFORMAT1 << ((i) * 2 + 16))
#define D3DFVF_TEXCOORDSIZE3(i) (D3DFVF_TEXTUREFORMAT3 << ((i) * 2 + 16))
#define D3DFVF_TEXCOORDSIZE2(i) (D3DFVF_TEXTUREFORMAT2 << ((i) * 2 + 16))
#define D3DFVF_TEXCOORDSIZE4(i) (D3DFVF_TEXTUREFORMAT4 << ((i) * 2 + 16))

/* A few small helpers shared by the device and the pure modules. */
static inline int d3d_guid_equal(const struct d3d_guid* a,
                                 const struct d3d_guid* b) {
  return a->data1 == b->data1 && a->data2 == b->data2 &&
         a->data3 == b->data3 &&
         a->data4[0] == b->data4[0] && a->data4[1] == b->data4[1] &&
         a->data4[2] == b->data4[2] && a->data4[3] == b->data4[3] &&
         a->data4[4] == b->data4[4] && a->data4[5] == b->data4[5] &&
         a->data4[6] == b->data4[6] && a->data4[7] == b->data4[7];
}

#endif /* SAB_D3D_TYPES_H */
