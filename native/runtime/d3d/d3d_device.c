#include "d3d_objects.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "d3d_fvf.h"
#include "d3d_gl.h"
#include "d3d_math.h"
#include "d3d_state.h"
#include "d3d_types.h"
#include "d3d_vtable.h"
#include "sab/guest.h"
#include "sab/gfx.h"

#define D3D_MAX_D3D7 8
#define D3D_MAX_DEVICES 8
#define D3D_MAX_VERTEX_BUFFERS 256
#define D3D_MAX_STATE_BLOCKS 32

struct d3d7_host {
  bool used;
  uint32_t object_va;
  uint32_t ddraw_va;
};

struct d3d_device_host {
  bool used;
  uint32_t object_va;
  uint32_t d3d7_va;
  struct d3d_device_state state;
  struct d3d_clipstatus_g clip_status;
};

struct d3d_vb_host {
  bool used;
  uint32_t object_va;
  struct d3d_vertexbufferdesc_g desc;
  uint32_t data_va;
  uint32_t bytes;
};

struct d3d_state_block {
  bool used;
  struct d3d_device_state state;
};

static struct d3d7_host g_d3d7[D3D_MAX_D3D7];
static struct d3d_device_host g_devices[D3D_MAX_DEVICES];
static struct d3d_vb_host g_vbs[D3D_MAX_VERTEX_BUFFERS];
static struct d3d_state_block g_blocks[D3D_MAX_STATE_BLOCKS];
static uint32_t g_enum_description;
static uint32_t g_enum_name;

/* ── Small helpers ────────────────────────────────────────────────────── */

static void write_guest_u32(uint32_t va, uint32_t value) {
  if (va) sab_wr32(va, value);
}

static float read_guest_float(uint32_t va) {
  float f;
  memcpy(&f, SAB_G2H(va), sizeof(f));
  return f;
}

static uint32_t object_index(uint32_t object_va) {
  uint32_t index = sab_rd32(object_va + 4);
  return index ? index - 1 : UINT32_MAX;
}

static void object_addref(uint32_t object_va) {
  if (object_va) sab_wr32(object_va + 8, sab_rd32(object_va + 8) + 1);
}

static uint32_t object_release(uint32_t object_va) {
  if (!object_va) return 0;
  uint32_t count = sab_rd32(object_va + 8);
  if (count == 0) return 0;
  count -= 1;
  sab_wr32(object_va + 8, count);
  return count;
}

static struct d3d7_host* get_d3d7(uint32_t object_va) {
  uint32_t i = object_index(object_va);
  if (i >= D3D_MAX_D3D7) return NULL;
  struct d3d7_host* h = &g_d3d7[i];
  return h->used && h->object_va == object_va ? h : NULL;
}

static struct d3d_device_host* get_device(uint32_t object_va) {
  uint32_t i = object_index(object_va);
  if (i >= D3D_MAX_DEVICES) return NULL;
  struct d3d_device_host* h = &g_devices[i];
  return h->used && h->object_va == object_va ? h : NULL;
}

static struct d3d_vb_host* get_vb(uint32_t object_va) {
  uint32_t i = object_index(object_va);
  if (i >= D3D_MAX_VERTEX_BUFFERS) return NULL;
  struct d3d_vb_host* h = &g_vbs[i];
  return h->used && h->object_va == object_va ? h : NULL;
}

static uint32_t guest_string(const char* s, uint32_t* cache) {
  if (!*cache) *cache = sab_guest_strdup(s);
  return *cache;
}

/* ddraw surfaces are COM objects; the D3D device holds references to its
 * render target and bound textures just like the real runtime. */
static uint32_t surface_addref(uint32_t surface_va) {
  if (!surface_va) return 0;
  uint32_t vtable = sab_rd32(surface_va);
  if (!vtable) return 0;
  uint32_t fn = sab_rd32(vtable + 4);
  uint32_t args[1] = {surface_va};
  return sab_call_guest(fn, 1, args);
}

static uint32_t surface_release(uint32_t surface_va) {
  if (!surface_va) return 0;
  uint32_t vtable = sab_rd32(surface_va);
  if (!vtable) return 0;
  uint32_t fn = sab_rd32(vtable + 8);
  uint32_t args[1] = {surface_va};
  return sab_call_guest(fn, 1, args);
}

/* ── Device capabilities ──────────────────────────────────────────────── */

static void fill_primcaps(struct d3d_primcaps_g* p) {
  memset(p, 0, sizeof(*p));
  p->size = sizeof(*p);
  p->misc_caps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CONFORMANT |
                 D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
                 D3DPMISCCAPS_CULLCCW;
  p->raster_caps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST |
                   D3DPRASTERCAPS_SUBPIXEL | D3DPRASTERCAPS_FOGVERTEX |
                   D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS |
                   D3DPRASTERCAPS_ZBIAS | D3DPRASTERCAPS_FOGRANGE |
                   D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG |
                   D3DPRASTERCAPS_ZFOG;
  p->zcmp_caps = D3DPCMPCAPS_ALL;
  p->src_blend_caps = D3DPBLENDCAPS_ALL;
  p->dest_blend_caps = D3DPBLENDCAPS_ALL;
  p->alpha_cmp_caps = D3DPCMPCAPS_ALL;
  p->shade_caps = D3DPSHADECAPS_COLORFLATRGB | D3DPSHADECAPS_COLORGOURAUDRGB |
                  D3DPSHADECAPS_SPECULARFLATRGB |
                  D3DPSHADECAPS_SPECULARGOURAUDRGB |
                  D3DPSHADECAPS_ALPHAFLATBLEND |
                  D3DPSHADECAPS_ALPHAGOURAUDBLEND |
                  D3DPSHADECAPS_FOGFLAT | D3DPSHADECAPS_FOGGOURAUD;
  p->texture_caps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA |
                    D3DPTEXTURECAPS_TRANSPARENCY | D3DPTEXTURECAPS_BORDER |
                    D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE |
                    D3DPTEXTURECAPS_PROJECTED;
  p->texture_filter_caps =
      D3DPTFILTERCAPS_NEAREST | D3DPTFILTERCAPS_LINEAR |
      D3DPTFILTERCAPS_MIPNEAREST | D3DPTFILTERCAPS_MIPLINEAR |
      D3DPTFILTERCAPS_LINEARMIPNEAREST | D3DPTFILTERCAPS_LINEARMIPLINEAR |
      D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
      D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MIPFPOINT |
      D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
      D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
  p->texture_blend_caps = D3DTBLENDCAPS_MODULATE | D3DTBLENDCAPS_MODULATEALPHA |
                          D3DTBLENDCAPS_COPY | D3DTBLENDCAPS_ADD;
  p->texture_address_caps = 0x00000001u | 0x00000002u | 0x00000004u |
                            0x00000008u | 0x00000010u;
}

static void fill_device_desc(struct d3d_devicedesc7_g* d,
                             const struct d3d_guid* guid) {
  memset(d, 0, sizeof(*d));
  d->dev_caps = D3DDEVCAPS_EXECUTESYSTEMMEMORY |
                D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                D3DDEVCAPS_DRAWPRIMTLVERTEX |
                D3DDEVCAPS_CANRENDERAFTERFLIP |
                D3DDEVCAPS_DRAWPRIMITIVES2 |
                D3DDEVCAPS_DRAWPRIMITIVES2EX |
                D3DDEVCAPS_HWTRANSFORMANDLIGHT |
                D3DDEVCAPS_HWRASTERIZATION;
  fill_primcaps(&d->line_caps);
  fill_primcaps(&d->tri_caps);
  d->device_render_bit_depth = DDBD_16 | DDBD_32;
  d->device_zbuffer_bit_depth = DDBD_16 | DDBD_24 | DDBD_32;
  d->min_texture_width = 1;
  d->min_texture_height = 1;
  d->max_texture_width = 2048;
  d->max_texture_height = 2048;
  d->max_texture_repeat = 2048;
  d->max_texture_aspect_ratio = 2048;
  d->max_anisotropy = 16;
  d->guard_band_left = -4096.0f;
  d->guard_band_top = -4096.0f;
  d->guard_band_right = 4096.0f;
  d->guard_band_bottom = 4096.0f;
  d->extents_adjust = 0.0f;
  d->stencil_caps = D3DSTENCILCAPS_ALL;
  d->fvf_caps = D3DMAX_TEXCOORDS;
  d->texture_op_caps = 0x00FFFFFFu;
  d->max_texture_blend_stages = D3DMAX_TEXTURE_STAGES;
  d->max_simultaneous_textures = D3DMAX_TEXTURE_STAGES;
  d->max_active_lights = D3DMAX_LIGHTS;
  d->max_vertex_w = 1.0e10f;
  d->device_guid = *guid;
  d->max_user_clip_planes = D3DMAXUSERCLIPPLANES;
  d->max_vertex_blend_matrices = 4;
  d->vertex_processing_caps =
      D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 |
      D3DVTXPCAPS_VERTEXFOG | D3DVTXPCAPS_DIRECTIONALLIGHTS |
      D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER;
}

static const struct d3d_guid* hal_guid(void) { return &IID_IDirect3DTnLHalDevice; }

/* ── Enumeration ──────────────────────────────────────────────────────── */

static void enum_zbuffer_formats(uint32_t callback, uint32_t context) {
  struct d3d_pixelformat_g pf;
  uint32_t va = sab_guest_alloc(sizeof(pf), 4);
  if (!va) return;
  const uint32_t sizes[3] = {16, 24, 32};
  for (int i = 0; i < 3; ++i) {
    memset(&pf, 0, sizeof(pf));
    pf.size = sizeof(pf);
    pf.flags = DDPF_ZBUFFER;
    pf.bit_count = sizes[i];
    if (sizes[i] == 16) {
      pf.g_mask = 0xFFFFu;
    } else if (sizes[i] == 24) {
      pf.g_mask = 0x00FFFFFFu;
    } else {
      pf.g_mask = 0x00FFFFFFu;
      pf.a_mask = 0xFF000000u;
    }
    memcpy(SAB_G2H(va), &pf, sizeof(pf));
    uint32_t args[2] = {va, context};
    uint32_t result = sab_call_guest(callback, 2, args);
    if (result != D3DENUMRET_OK) break;
  }
  sab_guest_free(va);
}

static void enum_texture_formats(uint32_t callback, uint32_t context) {
  struct d3d_pixelformat_g pf;
  uint32_t va = sab_guest_alloc(sizeof(pf), 4);
  if (!va) return;
  struct {
    uint32_t flags, bits, r, g, b, a;
  } entries[] = {
      {DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0x7C00u, 0x03E0u, 0x001Fu, 0x8000u},
      {DDPF_RGB, 16, 0xF800u, 0x07E0u, 0x001Fu, 0},
      {DDPF_RGB, 16, 0x7C00u, 0x03E0u, 0x001Fu, 0},
      {DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0x0F00u, 0x00F0u, 0x000Fu, 0xF000u},
      {DDPF_RGB | DDPF_ALPHAPIXELS, 32, 0x00FF0000u, 0x0000FF00u,
       0x000000FFu, 0xFF000000u},
      {DDPF_RGB, 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0},
      {DDPF_PALETTEINDEXED8, 8, 0, 0, 0, 0},
  };
  for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i) {
    memset(&pf, 0, sizeof(pf));
    pf.size = sizeof(pf);
    pf.flags = entries[i].flags;
    pf.bit_count = entries[i].bits;
    pf.r_mask = entries[i].r;
    pf.g_mask = entries[i].g;
    pf.b_mask = entries[i].b;
    pf.a_mask = entries[i].a;
    memcpy(SAB_G2H(va), &pf, sizeof(pf));
    uint32_t args[2] = {va, context};
    uint32_t result = sab_call_guest(callback, 2, args);
    if (result != D3DENUMRET_OK) break;
  }
  sab_guest_free(va);
}

/* ── Method forward declarations ──────────────────────────────────────── */

static void d3d7_QueryInterface(void);
static void d3d7_AddRef(void);
static void d3d7_Release(void);
static void d3d7_EnumDevices(void);
static void d3d7_CreateDevice(void);
static void d3d7_CreateVertexBuffer(void);
static void d3d7_EnumZBufferFormats(void);
static void d3d7_EvictManagedTextures(void);

static void dev_QueryInterface(void);
static void dev_AddRef(void);
static void dev_Release(void);
static void dev_GetCaps(void);
static void dev_EnumTextureFormats(void);
static void dev_BeginScene(void);
static void dev_EndScene(void);
static void dev_GetDirect3D(void);
static void dev_SetRenderTarget(void);
static void dev_GetRenderTarget(void);
static void dev_Clear(void);
static void dev_SetTransform(void);
static void dev_GetTransform(void);
static void dev_SetViewport(void);
static void dev_MultiplyTransform(void);
static void dev_GetViewport(void);
static void dev_SetMaterial(void);
static void dev_GetMaterial(void);
static void dev_SetLight(void);
static void dev_GetLight(void);
static void dev_SetRenderState(void);
static void dev_GetRenderState(void);
static void dev_BeginStateBlock(void);
static void dev_EndStateBlock(void);
static void dev_PreLoad(void);
static void dev_DrawPrimitive(void);
static void dev_DrawIndexedPrimitive(void);
static void dev_SetClipStatus(void);
static void dev_GetClipStatus(void);
static void dev_DrawPrimitiveStrided(void);
static void dev_DrawIndexedPrimitiveStrided(void);
static void dev_DrawPrimitiveVB(void);
static void dev_DrawIndexedPrimitiveVB(void);
static void dev_ComputeSphereVisibility(void);
static void dev_GetTexture(void);
static void dev_SetTexture(void);
static void dev_GetTextureStageState(void);
static void dev_SetTextureStageState(void);
static void dev_ValidateDevice(void);
static void dev_ApplyStateBlock(void);
static void dev_CaptureStateBlock(void);
static void dev_DeleteStateBlock(void);
static void dev_CreateStateBlock(void);
static void dev_Load(void);
static void dev_LightEnable(void);
static void dev_GetLightEnable(void);
static void dev_SetClipPlane(void);
static void dev_GetClipPlane(void);
static void dev_GetInfo(void);

static void vb_QueryInterface(void);
static void vb_AddRef(void);
static void vb_Release(void);
static void vb_Lock(void);
static void vb_Unlock(void);
static void vb_ProcessVertices(void);
static void vb_GetVertexBufferDesc(void);
static void vb_Optimize(void);
static void vb_ProcessVerticesStrided(void);

/* ── Method tables ────────────────────────────────────────────────────── */

static const struct sab_com_method g_d3d7_methods[D3D7_METHOD_COUNT] = {
    {"IDirect3D7::QueryInterface", d3d7_QueryInterface, 12},
    {"IDirect3D7::AddRef", d3d7_AddRef, 4},
    {"IDirect3D7::Release", d3d7_Release, 4},
    {"IDirect3D7::EnumDevices", d3d7_EnumDevices, 12},
    {"IDirect3D7::CreateDevice", d3d7_CreateDevice, 16},
    {"IDirect3D7::CreateVertexBuffer", d3d7_CreateVertexBuffer, 16},
    {"IDirect3D7::EnumZBufferFormats", d3d7_EnumZBufferFormats, 16},
    {"IDirect3D7::EvictManagedTextures", d3d7_EvictManagedTextures, 4},
};

static const struct sab_com_method g_device_methods[D3DDEV_METHOD_COUNT] = {
    {"IDirect3DDevice7::QueryInterface", dev_QueryInterface, 12},
    {"IDirect3DDevice7::AddRef", dev_AddRef, 4},
    {"IDirect3DDevice7::Release", dev_Release, 4},
    {"IDirect3DDevice7::GetCaps", dev_GetCaps, 8},
    {"IDirect3DDevice7::EnumTextureFormats", dev_EnumTextureFormats, 12},
    {"IDirect3DDevice7::BeginScene", dev_BeginScene, 4},
    {"IDirect3DDevice7::EndScene", dev_EndScene, 4},
    {"IDirect3DDevice7::GetDirect3D", dev_GetDirect3D, 8},
    {"IDirect3DDevice7::SetRenderTarget", dev_SetRenderTarget, 12},
    {"IDirect3DDevice7::GetRenderTarget", dev_GetRenderTarget, 8},
    {"IDirect3DDevice7::Clear", dev_Clear, 28},
    {"IDirect3DDevice7::SetTransform", dev_SetTransform, 12},
    {"IDirect3DDevice7::GetTransform", dev_GetTransform, 12},
    {"IDirect3DDevice7::SetViewport", dev_SetViewport, 8},
    {"IDirect3DDevice7::MultiplyTransform", dev_MultiplyTransform, 12},
    {"IDirect3DDevice7::GetViewport", dev_GetViewport, 8},
    {"IDirect3DDevice7::SetMaterial", dev_SetMaterial, 8},
    {"IDirect3DDevice7::GetMaterial", dev_GetMaterial, 8},
    {"IDirect3DDevice7::SetLight", dev_SetLight, 12},
    {"IDirect3DDevice7::GetLight", dev_GetLight, 12},
    {"IDirect3DDevice7::SetRenderState", dev_SetRenderState, 12},
    {"IDirect3DDevice7::GetRenderState", dev_GetRenderState, 12},
    {"IDirect3DDevice7::BeginStateBlock", dev_BeginStateBlock, 4},
    {"IDirect3DDevice7::EndStateBlock", dev_EndStateBlock, 8},
    {"IDirect3DDevice7::PreLoad", dev_PreLoad, 8},
    {"IDirect3DDevice7::DrawPrimitive", dev_DrawPrimitive, 24},
    {"IDirect3DDevice7::DrawIndexedPrimitive", dev_DrawIndexedPrimitive, 32},
    {"IDirect3DDevice7::SetClipStatus", dev_SetClipStatus, 8},
    {"IDirect3DDevice7::GetClipStatus", dev_GetClipStatus, 8},
    {"IDirect3DDevice7::DrawPrimitiveStrided", dev_DrawPrimitiveStrided, 24},
    {"IDirect3DDevice7::DrawIndexedPrimitiveStrided",
     dev_DrawIndexedPrimitiveStrided, 32},
    {"IDirect3DDevice7::DrawPrimitiveVB", dev_DrawPrimitiveVB, 24},
    {"IDirect3DDevice7::DrawIndexedPrimitiveVB", dev_DrawIndexedPrimitiveVB, 32},
    {"IDirect3DDevice7::ComputeSphereVisibility", dev_ComputeSphereVisibility,
     24},
    {"IDirect3DDevice7::GetTexture", dev_GetTexture, 12},
    {"IDirect3DDevice7::SetTexture", dev_SetTexture, 12},
    {"IDirect3DDevice7::GetTextureStageState", dev_GetTextureStageState, 16},
    {"IDirect3DDevice7::SetTextureStageState", dev_SetTextureStageState, 16},
    {"IDirect3DDevice7::ValidateDevice", dev_ValidateDevice, 8},
    {"IDirect3DDevice7::ApplyStateBlock", dev_ApplyStateBlock, 8},
    {"IDirect3DDevice7::CaptureStateBlock", dev_CaptureStateBlock, 8},
    {"IDirect3DDevice7::DeleteStateBlock", dev_DeleteStateBlock, 8},
    {"IDirect3DDevice7::CreateStateBlock", dev_CreateStateBlock, 12},
    {"IDirect3DDevice7::Load", dev_Load, 24},
    {"IDirect3DDevice7::LightEnable", dev_LightEnable, 12},
    {"IDirect3DDevice7::GetLightEnable", dev_GetLightEnable, 12},
    {"IDirect3DDevice7::SetClipPlane", dev_SetClipPlane, 12},
    {"IDirect3DDevice7::GetClipPlane", dev_GetClipPlane, 12},
    {"IDirect3DDevice7::GetInfo", dev_GetInfo, 16},
};

static const struct sab_com_method g_vb_methods[D3DVB_METHOD_COUNT] = {
    {"IDirect3DVertexBuffer7::QueryInterface", vb_QueryInterface, 12},
    {"IDirect3DVertexBuffer7::AddRef", vb_AddRef, 4},
    {"IDirect3DVertexBuffer7::Release", vb_Release, 4},
    {"IDirect3DVertexBuffer7::Lock", vb_Lock, 16},
    {"IDirect3DVertexBuffer7::Unlock", vb_Unlock, 4},
    {"IDirect3DVertexBuffer7::ProcessVertices", vb_ProcessVertices, 32},
    {"IDirect3DVertexBuffer7::GetVertexBufferDesc", vb_GetVertexBufferDesc, 8},
    {"IDirect3DVertexBuffer7::Optimize", vb_Optimize, 12},
    {"IDirect3DVertexBuffer7::ProcessVerticesStrided", vb_ProcessVerticesStrided,
     32},
};

const struct sab_com_method* d3d7_method_table(size_t* count) {
  if (count) *count = D3D7_METHOD_COUNT;
  return g_d3d7_methods;
}
const struct sab_com_method* d3d_device_method_table(size_t* count) {
  if (count) *count = D3DDEV_METHOD_COUNT;
  return g_device_methods;
}
const struct sab_com_method* d3d_vb_method_table(size_t* count) {
  if (count) *count = D3DVB_METHOD_COUNT;
  return g_vb_methods;
}

/* ── Object creation ──────────────────────────────────────────────────── */

uint32_t d3d7_create(uint32_t ddraw_object_va) {
  int slot = -1;
  for (int i = 0; i < D3D_MAX_D3D7; ++i) {
    if (!g_d3d7[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) return 0;
  uint32_t object = sab_com_new(g_d3d7_methods, D3D7_METHOD_COUNT, 8);
  if (!object) return 0;
  g_d3d7[slot].used = true;
  g_d3d7[slot].object_va = object;
  g_d3d7[slot].ddraw_va = ddraw_object_va;
  sab_wr32(object + 4, (uint32_t)slot + 1);
  sab_wr32(object + 8, 1);
  return object;
}

static uint32_t create_device_object(struct d3d_device_host* host) {
  uint32_t object = sab_com_new(g_device_methods, D3DDEV_METHOD_COUNT, 8);
  if (!object) return 0;
  host->object_va = object;
  sab_wr32(object + 4, (uint32_t)(host - g_devices) + 1);
  sab_wr32(object + 8, 1);
  return object;
}

static uint32_t create_vb_object(struct d3d_vb_host* host) {
  uint32_t object = sab_com_new(g_vb_methods, D3DVB_METHOD_COUNT, 8);
  if (!object) return 0;
  host->object_va = object;
  sab_wr32(object + 4, (uint32_t)(host - g_vbs) + 1);
  sab_wr32(object + 8, 1);
  return object;
}

/* ── IUnknown ─────────────────────────────────────────────────────────── */

static void query_interface(uint32_t this_va, const struct d3d_guid* ids,
                            size_t id_count) {
  uint32_t riid_va = ARG(1);
  uint32_t out_va = ARG(2);
  if (!riid_va) {
    write_guest_u32(out_va, 0);
    g_eax = SAB_E_INVALIDARG;
    return;
  }
  struct d3d_guid riid;
  memcpy(&riid, SAB_G2H(riid_va), sizeof(riid));
  struct d3d_guid iunknown = SAB_GUID_INIT(0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
  bool match = d3d_guid_equal(&riid, &iunknown);
  for (size_t i = 0; i < id_count && !match; ++i) {
    if (d3d_guid_equal(&riid, &ids[i])) match = true;
  }
  if (match) {
    object_addref(this_va);
    write_guest_u32(out_va, this_va);
    g_eax = D3D_OK;
  } else {
    write_guest_u32(out_va, 0);
    g_eax = SAB_E_NOINTERFACE;
  }
}

static void d3d7_QueryInterface(void) {
  static const struct d3d_guid ids[1] = {SAB_GUID_INIT(
      0xF5049E77u, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8)};
  query_interface(ARG(0), ids, 1);
}

static void dev_QueryInterface(void) {
  static const struct d3d_guid ids[1] = {SAB_GUID_INIT(
      0xF5049E79u, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8)};
  query_interface(ARG(0), ids, 1);
}

static void vb_QueryInterface(void) {
  static const struct d3d_guid ids[1] = {SAB_GUID_INIT(
      0xF5049E7Du, 0x4861, 0x11D2, 0xA4, 0x07, 0x00, 0xA0, 0xC9, 0x06, 0x29, 0xA8)};
  query_interface(ARG(0), ids, 1);
}

static void d3d7_AddRef(void) {
  uint32_t this_va = ARG(0);
  object_addref(this_va);
  g_eax = sab_rd32(this_va + 8);
}

static void dev_AddRef(void) {
  uint32_t this_va = ARG(0);
  object_addref(this_va);
  g_eax = sab_rd32(this_va + 8);
}

static void vb_AddRef(void) {
  uint32_t this_va = ARG(0);
  object_addref(this_va);
  g_eax = sab_rd32(this_va + 8);
}

static void d3d7_Release(void) {
  uint32_t this_va = ARG(0);
  uint32_t count = object_release(this_va);
  if (count == 0) {
    struct d3d7_host* h = get_d3d7(this_va);
    if (h) h->used = false;
  }
  g_eax = count;
}

static void dev_Release(void) {
  uint32_t this_va = ARG(0);
  uint32_t count = object_release(this_va);
  if (count == 0) {
    struct d3d_device_host* h = get_device(this_va);
    if (h) {
      for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i)
        surface_release(h->state.texture_va[i]);
      surface_release(h->state.render_target_va);
      surface_release(h->state.original_render_target_va);
      h->used = false;
    }
  }
  g_eax = count;
}

static void vb_Release(void) {
  uint32_t this_va = ARG(0);
  uint32_t count = object_release(this_va);
  if (count == 0) {
    struct d3d_vb_host* h = get_vb(this_va);
    if (h) {
      if (h->data_va) sab_guest_free(h->data_va);
      h->used = false;
      h->data_va = 0;
    }
  }
  g_eax = count;
}

/* ── IDirect3D7 ───────────────────────────────────────────────────────── */

static void d3d7_EnumDevices(void) {
  uint32_t callback = ARG(1);
  uint32_t context = ARG(2);
  if (!callback) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_devicedesc7_g desc;
  fill_device_desc(&desc, hal_guid());
  uint32_t desc_va = sab_guest_alloc(sizeof(desc), 4);
  if (!desc_va) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  memcpy(SAB_G2H(desc_va), &desc, sizeof(desc));
  uint32_t desc_str = guest_string("SAB Direct3D HAL device", &g_enum_description);
  uint32_t name_str = guest_string("SAB Direct3D HAL", &g_enum_name);
  uint32_t args[4] = {desc_str, name_str, desc_va, context};
  sab_call_guest(callback, 4, args);
  sab_guest_free(desc_va);
  g_eax = D3D_OK;
}

static void d3d7_CreateDevice(void) {
  uint32_t this_va = ARG(0);
  uint32_t clsid_va = ARG(1);
  uint32_t surface_va = ARG(2);
  uint32_t out_va = ARG(3);
  if (!get_d3d7(this_va) || !clsid_va || !out_va || !surface_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_guid clsid;
  memcpy(&clsid, SAB_G2H(clsid_va), sizeof(clsid));
  if (!d3d_guid_equal(&clsid, &IID_IDirect3DTnLHalDevice) &&
      !d3d_guid_equal(&clsid, &IID_IDirect3DHALDevice) &&
      !d3d_guid_equal(&clsid, &IID_IDirect3DRGBDevice)) {
    g_eax = D3DERR_INVALID_DEVICE;
    return;
  }
  struct sab_surface* surface = sab_surface_from_guest(surface_va);
  if (!surface) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  int slot = -1;
  for (int i = 0; i < D3D_MAX_DEVICES; ++i) {
    if (!g_devices[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  struct d3d_device_host* host = &g_devices[slot];
  memset(host, 0, sizeof(*host));
  host->used = true;
  host->d3d7_va = this_va;
  d3d_device_state_init(&host->state, surface->width ? surface->width : 640,
                        surface->height ? surface->height : 480);
  host->state.target_width = surface->width;
  host->state.target_height = surface->height;
  host->state.render_target_va = 0;
  host->state.original_render_target_va = surface_va;
  surface_addref(surface_va);
  uint32_t object = create_device_object(host);
  if (!object) {
    host->used = false;
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  write_guest_u32(out_va, object);
  g_eax = D3D_OK;
}

static void d3d7_CreateVertexBuffer(void) {
  uint32_t desc_va = ARG(1);
  uint32_t out_va = ARG(2);
  if (!desc_va || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_vertexbufferdesc_g desc;
  memcpy(&desc, SAB_G2H(desc_va), sizeof(desc));
  struct d3d_fvf_layout layout;
  if (desc.size != sizeof(desc) || desc.num_vertices == 0 ||
      desc.num_vertices > D3DMAXNUMVERTICES ||
      !d3d_fvf_decode(desc.fvf, &layout)) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  uint64_t bytes64 = (uint64_t)layout.stride * desc.num_vertices;
  if (bytes64 > 0x7FFFFFFFu) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  int slot = -1;
  for (int i = 0; i < D3D_MAX_VERTEX_BUFFERS; ++i) {
    if (!g_vbs[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  struct d3d_vb_host* host = &g_vbs[slot];
  memset(host, 0, sizeof(*host));
  host->data_va = sab_guest_alloc((uint32_t)bytes64, 4);
  if (!host->data_va) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  host->used = true;
  host->desc = desc;
  host->bytes = (uint32_t)bytes64;
  uint32_t object = create_vb_object(host);
  if (!object) {
    host->used = false;
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  write_guest_u32(out_va, object);
  g_eax = D3D_OK;
}

static void d3d7_EnumZBufferFormats(void) {
  uint32_t callback = ARG(2);
  uint32_t context = ARG(3);
  if (!callback) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  enum_zbuffer_formats(callback, context);
  g_eax = D3D_OK;
}

static void d3d7_EvictManagedTextures(void) { g_eax = D3D_OK; }

/* ── Device: scene, caps, targets, clear ──────────────────────────────── */

static void dev_GetCaps(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t out_va = ARG(1);
  if (!host || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_devicedesc7_g desc;
  fill_device_desc(&desc, hal_guid());
  memcpy(SAB_G2H(out_va), &desc, sizeof(desc));
  g_eax = D3D_OK;
}

static void dev_EnumTextureFormats(void) {
  uint32_t callback = ARG(1);
  uint32_t context = ARG(2);
  if (!get_device(ARG(0)) || !callback) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  enum_texture_formats(callback, context);
  g_eax = D3D_OK;
}

static void dev_BeginScene(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  host->state.in_scene = true;
  g_eax = D3D_OK;
}

static void dev_EndScene(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  host->state.in_scene = false;
  g_eax = D3D_OK;
}

static void dev_GetDirect3D(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t out_va = ARG(1);
  if (!host || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  object_addref(host->d3d7_va);
  write_guest_u32(out_va, host->d3d7_va);
  g_eax = D3D_OK;
}

static void dev_SetRenderTarget(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t surface_va = ARG(1);
  uint32_t flags = ARG(2);
  if (!host || flags != 0) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct sab_surface* surface = NULL;
  if (surface_va) {
    surface = sab_surface_from_guest(surface_va);
    if (!surface) {
      g_eax = D3DERR_INVALIDPARAMS;
      return;
    }
  }
  if (!surface) surface_va = 0;
  if (surface_va == host->state.original_render_target_va) surface_va = 0;
  if (surface_va != host->state.render_target_va) {
    surface_addref(surface_va);
    surface_release(host->state.render_target_va);
    host->state.render_target_va = surface_va;
  }
  if (!surface_va) {
    surface = sab_surface_from_guest(host->state.original_render_target_va);
  }
  if (surface) {
    host->state.target_width = surface->width;
    host->state.target_height = surface->height;
  }
  g_eax = D3D_OK;
}

static void dev_GetRenderTarget(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t out_va = ARG(1);
  if (!host || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  uint32_t va = host->state.render_target_va
                    ? host->state.render_target_va
                    : host->state.original_render_target_va;
  surface_addref(va);
  write_guest_u32(out_va, va);
  g_eax = D3D_OK;
}

static void dev_Clear(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  uint32_t count = ARG(1);
  uint32_t rects_va = ARG(2);
  uint32_t flags = ARG(3);
  uint32_t color = ARG(4);
  uint32_t z_bits = ARG(5);
  uint32_t stencil = ARG(6);
  float z;
  memcpy(&z, &z_bits, sizeof(z));
  if (count && !rects_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_rect_g* rects = NULL;
  if (count) {
    rects = (struct d3d_rect_g*)malloc((size_t)count * sizeof(*rects));
    if (!rects) {
      g_eax = SAB_E_OUTOFMEMORY;
      return;
    }
    memcpy(rects, SAB_G2H(rects_va), (size_t)count * sizeof(*rects));
  }
  bool ok = d3d_gl_clear(&host->state, flags, color, z, stencil, count, rects);
  free(rects);
  g_eax = ok ? D3D_OK : D3DERR_INVALIDPARAMS;
}

/* ── Device: transforms, viewport, material, lights ───────────────────── */

static struct d3d_mat4* transform_slot(struct d3d_device_state* s,
                                       uint32_t state) {
  switch (state) {
    case D3DTRANSFORMSTATE_WORLD: return &s->world[0];
    case D3DTRANSFORMSTATE_WORLD1: return &s->world[1];
    case D3DTRANSFORMSTATE_WORLD2: return &s->world[2];
    case D3DTRANSFORMSTATE_WORLD3: return &s->world[3];
    case D3DTRANSFORMSTATE_VIEW: return &s->view;
    case D3DTRANSFORMSTATE_PROJECTION: return &s->projection;
    default:
      if (state >= D3DTRANSFORMSTATE_TEXTURE0 &&
          state < D3DTRANSFORMSTATE_TEXTURE0 + D3DMAX_TEXTURE_STAGES) {
        return &s->texture_matrix[state - D3DTRANSFORMSTATE_TEXTURE0];
      }
      return NULL;
  }
}

static void dev_SetTransform(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t state = ARG(1);
  uint32_t matrix_va = ARG(2);
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_mat4* slot = transform_slot(&host->state, state);
  if (!slot) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  if (!matrix_va) {
    d3d_mat4_identity(slot);
  } else {
    memcpy(slot->m, SAB_G2H(matrix_va), sizeof(slot->m));
  }
  g_eax = D3D_OK;
}

static void dev_GetTransform(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t state = ARG(1);
  uint32_t matrix_va = ARG(2);
  if (!host || !matrix_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_mat4* slot = transform_slot(&host->state, state);
  if (!slot) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(matrix_va), slot->m, sizeof(slot->m));
  g_eax = D3D_OK;
}

static void dev_MultiplyTransform(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t state = ARG(1);
  uint32_t matrix_va = ARG(2);
  if (!host || !matrix_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_mat4* slot = transform_slot(&host->state, state);
  if (!slot) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_mat4 rhs;
  memcpy(rhs.m, SAB_G2H(matrix_va), sizeof(rhs.m));
  struct d3d_mat4 result;
  d3d_mat4_multiply(&result, slot, &rhs);
  *slot = result;
  g_eax = D3D_OK;
}

static void dev_SetViewport(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t vp_va = ARG(1);
  if (!host || !vp_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_viewport7_g vp;
  memcpy(&vp, SAB_G2H(vp_va), sizeof(vp));
  if (vp.width == 0 || vp.height == 0 || vp.x + vp.width > host->state.target_width ||
      vp.y + vp.height > host->state.target_height) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  host->state.viewport = vp;
  g_eax = D3D_OK;
}

static void dev_GetViewport(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t vp_va = ARG(1);
  if (!host || !vp_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(vp_va), &host->state.viewport, sizeof(host->state.viewport));
  g_eax = D3D_OK;
}

static void dev_SetMaterial(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t mat_va = ARG(1);
  if (!host || !mat_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(&host->state.material, SAB_G2H(mat_va), sizeof(host->state.material));
  g_eax = D3D_OK;
}

static void dev_GetMaterial(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t mat_va = ARG(1);
  if (!host || !mat_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(mat_va), &host->state.material, sizeof(host->state.material));
  g_eax = D3D_OK;
}

static void dev_SetLight(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t index = ARG(1);
  uint32_t light_va = ARG(2);
  if (!host || !light_va || index >= D3DMAX_LIGHTS) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(&host->state.light[index], SAB_G2H(light_va),
         sizeof(host->state.light[index]));
  g_eax = D3D_OK;
}

static void dev_GetLight(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t index = ARG(1);
  uint32_t light_va = ARG(2);
  if (!host || !light_va || index >= D3DMAX_LIGHTS) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(light_va), &host->state.light[index],
         sizeof(host->state.light[index]));
  g_eax = D3D_OK;
}

static void dev_SetRenderState(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t state = ARG(1);
  uint32_t value = ARG(2);
  if (!host || state >= D3DRS_MAX) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  host->state.render_state[state] = value;
  g_eax = D3D_OK;
}

static void dev_GetRenderState(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t state = ARG(1);
  uint32_t out_va = ARG(2);
  if (!host || !out_va || state >= D3DRS_MAX) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  write_guest_u32(out_va, host->state.render_state[state]);
  g_eax = D3D_OK;
}

static void dev_SetTextureStageState(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t stage = ARG(1);
  uint32_t type = ARG(2);
  uint32_t value = ARG(3);
  if (!host || stage >= D3DMAX_TEXTURE_STAGES || type == 0 ||
      type >= D3DTSS_MAX) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  host->state.stage[stage].state[type] = value;
  g_eax = D3D_OK;
}

static void dev_GetTextureStageState(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t stage = ARG(1);
  uint32_t type = ARG(2);
  uint32_t out_va = ARG(3);
  if (!host || !out_va || stage >= D3DMAX_TEXTURE_STAGES || type == 0 ||
      type >= D3DTSS_MAX) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  write_guest_u32(out_va, host->state.stage[stage].state[type]);
  g_eax = D3D_OK;
}

static void dev_LightEnable(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t index = ARG(1);
  uint32_t enable = ARG(2);
  if (!host || index >= D3DMAX_LIGHTS) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  host->state.light_enabled[index] = enable != 0;
  g_eax = D3D_OK;
}

static void dev_GetLightEnable(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t index = ARG(1);
  uint32_t out_va = ARG(2);
  if (!host || !out_va || index >= D3DMAX_LIGHTS) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  write_guest_u32(out_va, host->state.light_enabled[index] ? 1 : 0);
  g_eax = D3D_OK;
}

static void dev_SetClipPlane(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t index = ARG(1);
  uint32_t plane_va = ARG(2);
  if (!host || !plane_va || index >= D3DMAXUSERCLIPPLANES) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(host->state.clip_plane[index], SAB_G2H(plane_va), 4 * sizeof(float));
  g_eax = D3D_OK;
}

static void dev_GetClipPlane(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t index = ARG(1);
  uint32_t plane_va = ARG(2);
  if (!host || !plane_va || index >= D3DMAXUSERCLIPPLANES) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(plane_va), host->state.clip_plane[index], 4 * sizeof(float));
  g_eax = D3D_OK;
}

/* ── Device: textures ─────────────────────────────────────────────────── */

static void dev_SetTexture(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t stage = ARG(1);
  uint32_t surface_va = ARG(2);
  if (!host || stage >= D3DMAX_TEXTURE_STAGES) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  if (surface_va && !sab_surface_from_guest(surface_va)) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  if (surface_va != host->state.texture_va[stage]) {
    surface_addref(surface_va);
    surface_release(host->state.texture_va[stage]);
    host->state.texture_va[stage] = surface_va;
  }
  g_eax = D3D_OK;
}

static void dev_GetTexture(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t stage = ARG(1);
  uint32_t out_va = ARG(2);
  if (!host || !out_va || stage >= D3DMAX_TEXTURE_STAGES) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  surface_addref(host->state.texture_va[stage]);
  write_guest_u32(out_va, host->state.texture_va[stage]);
  g_eax = D3D_OK;
}

/* ── Device: draws ────────────────────────────────────────────────────── */

static bool prepare_stream(const struct d3d_fvf_layout* layout,
                           struct d3d_vertex_stream* stream) {
  memset(stream, 0, sizeof(*stream));
  stream->fvf = layout->fvf;
  stream->layout = *layout;
  return true;
}

static uint32_t draw_primitive(struct d3d_device_host* host, uint32_t primitive,
                               uint32_t fvf, uint32_t vertices_va,
                               uint32_t vertex_count, uint32_t indices_va,
                               uint32_t index_count) {
  struct d3d_fvf_layout layout;
  if (!d3d_fvf_decode(fvf, &layout)) return D3DERR_INVALIDVERTEXTYPE;
  if ((!vertices_va && vertex_count) || (index_count && !indices_va))
    return D3DERR_INVALIDPARAMS;
  struct d3d_vertex_stream stream;
  prepare_stream(&layout, &stream);
  stream.vertex_count = vertex_count;
  stream.data_va = vertices_va;
  return d3d_gl_draw(&host->state, primitive, &stream, indices_va, index_count)
             ? D3D_OK
             : D3DERR_INVALIDPARAMS;
}

static void dev_DrawPrimitive(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  g_eax = draw_primitive(host, ARG(1), ARG(2), ARG(3), ARG(4), 0, 0);
}

static void dev_DrawIndexedPrimitive(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  g_eax = draw_primitive(host, ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6));
}

static void dev_DrawPrimitiveStrided(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t primitive = ARG(1);
  uint32_t fvf = ARG(2);
  uint32_t strided_va = ARG(3);
  uint32_t count = ARG(4);
  if (!host || !strided_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_fvf_layout layout;
  if (!d3d_fvf_decode(fvf, &layout)) {
    g_eax = D3DERR_INVALIDVERTEXTYPE;
    return;
  }
  struct d3d_drawprimstrided_g strided;
  memcpy(&strided, SAB_G2H(strided_va), sizeof(strided));
  if (!strided.position.data && count) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_vertex_stream stream;
  prepare_stream(&layout, &stream);
  stream.vertex_count = count;
  stream.strided = &strided;
  g_eax = d3d_gl_draw(&host->state, primitive, &stream, 0, 0)
              ? D3D_OK
              : D3DERR_INVALIDPARAMS;
}

static void dev_DrawIndexedPrimitiveStrided(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t primitive = ARG(1);
  uint32_t fvf = ARG(2);
  uint32_t strided_va = ARG(3);
  uint32_t count = ARG(4);
  uint32_t indices_va = ARG(5);
  uint32_t index_count = ARG(6);
  if (!host || !strided_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_fvf_layout layout;
  if (!d3d_fvf_decode(fvf, &layout)) {
    g_eax = D3DERR_INVALIDVERTEXTYPE;
    return;
  }
  struct d3d_drawprimstrided_g strided;
  memcpy(&strided, SAB_G2H(strided_va), sizeof(strided));
  if ((!strided.position.data && count) || (index_count && !indices_va)) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_vertex_stream stream;
  prepare_stream(&layout, &stream);
  stream.vertex_count = count;
  stream.strided = &strided;
  g_eax = d3d_gl_draw(&host->state, primitive, &stream, indices_va, index_count)
              ? D3D_OK
              : D3DERR_INVALIDPARAMS;
}

static void dev_DrawPrimitiveVB(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  struct d3d_vb_host* vb = get_vb(ARG(2));
  uint32_t start = ARG(3);
  uint32_t count = ARG(4);
  if (!host || !vb || start > vb->desc.num_vertices ||
      count > vb->desc.num_vertices - start) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_fvf_layout layout;
  if (!d3d_fvf_decode(vb->desc.fvf, &layout)) {
    g_eax = D3DERR_INVALIDVERTEXTYPE;
    return;
  }
  struct d3d_vertex_stream stream;
  prepare_stream(&layout, &stream);
  stream.vertex_count = count;
  stream.data_va = vb->data_va + start * layout.stride;
  g_eax = d3d_gl_draw(&host->state, ARG(1), &stream, 0, 0)
              ? D3D_OK
              : D3DERR_INVALIDPARAMS;
}

static void dev_DrawIndexedPrimitiveVB(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  struct d3d_vb_host* vb = get_vb(ARG(2));
  uint32_t start = ARG(3);
  uint32_t count = ARG(4);
  uint32_t indices_va = ARG(5);
  uint32_t index_count = ARG(6);
  if (!host || !vb || !indices_va || start > vb->desc.num_vertices ||
      count > vb->desc.num_vertices - start) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_fvf_layout layout;
  if (!d3d_fvf_decode(vb->desc.fvf, &layout)) {
    g_eax = D3DERR_INVALIDVERTEXTYPE;
    return;
  }
  struct d3d_vertex_stream stream;
  prepare_stream(&layout, &stream);
  /* D3D7 indices are relative to the vertex buffer, so expose the whole
   * buffer and let the draw validate the index range. */
  stream.vertex_count = vb->desc.num_vertices;
  stream.data_va = vb->data_va;
  g_eax = d3d_gl_draw(&host->state, ARG(1), &stream, indices_va, index_count)
              ? D3D_OK
              : D3DERR_INVALIDPARAMS;
}

/* ── Device: misc queries ─────────────────────────────────────────────── */

static void dev_ComputeSphereVisibility(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t centers_va = ARG(1);
  uint32_t radii_va = ARG(2);
  uint32_t count = ARG(3);
  uint32_t flags = ARG(4);
  uint32_t out_va = ARG(5);
  if (!host || flags != 0 || (count && (!centers_va || !radii_va || !out_va))) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_mat4 world_view, wvp;
  d3d_mat4_multiply(&world_view, &host->state.world[0], &host->state.view);
  d3d_mat4_multiply(&wvp, &world_view, &host->state.projection);

  for (uint32_t i = 0; i < count; ++i) {
    float center[3];
    for (int c = 0; c < 3; ++c)
      center[c] = read_guest_float(centers_va + i * 12u + (uint32_t)c * 4u);
    float radius = read_guest_float(radii_va + i * 4u);
    float p[4] = {center[0], center[1], center[2], 1.0f};
    float clip[4];
    d3d_mat4_transform(&wvp, p, clip);
    /* Conservative clip-space radius: the largest coordinate change from a
     * world-space offset of `radius` along each axis. */
    float clip_radius = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
      float q[4] = {center[0], center[1], center[2], 1.0f};
      q[axis] += radius;
      float cq[4];
      d3d_mat4_transform(&wvp, q, cq);
      for (int c = 0; c < 4; ++c) {
        float d = fabsf(cq[c] - clip[c]);
        if (d > clip_radius) clip_radius = d;
      }
    }
    const float d[6] = {
        clip[0] + clip[3], -clip[0] + clip[3], clip[1] + clip[3],
        -clip[1] + clip[3], clip[2], clip[3] - clip[2]};
    uint32_t status = D3DVIS_INSIDE_FRUSTUM;
    bool outside = false, intersect = false;
    for (int pl = 0; pl < 6; ++pl) {
      if (d[pl] > clip_radius) {
        /* fully inside this plane */
      } else if (d[pl] < -clip_radius) {
        status |= (2u << (2 + pl * 2));
        outside = true;
      } else {
        status |= (1u << (2 + pl * 2));
        intersect = true;
      }
    }
    if (outside) status |= D3DVIS_OUTSIDE_FRUSTUM;
    else if (intersect) status |= D3DVIS_INTERSECT_FRUSTUM;
    else status |= D3DVIS_INSIDE_FRUSTUM;
    write_guest_u32(out_va + i * 4u, status);
  }
  g_eax = D3D_OK;
}

static void dev_SetClipStatus(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t status_va = ARG(1);
  if (!host || !status_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(&host->clip_status, SAB_G2H(status_va), sizeof(host->clip_status));
  g_eax = D3D_OK;
}

static void dev_GetClipStatus(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t status_va = ARG(1);
  if (!host || !status_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(status_va), &host->clip_status, sizeof(host->clip_status));
  g_eax = D3D_OK;
}

static void dev_ValidateDevice(void) {
  uint32_t out_va = ARG(1);
  if (!get_device(ARG(0)) || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  write_guest_u32(out_va, 1);
  g_eax = D3D_OK;
}

static void dev_GetInfo(void) {
  uint32_t info_id = ARG(1);
  uint32_t info_va = ARG(2);
  uint32_t size = ARG(3);
  if (!get_device(ARG(0)) || !info_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  if (info_id != D3DDEVINFOID_TEXTUREMANAGER &&
      info_id != D3DDEVINFOID_D3DTEXTUREMANAGER &&
      info_id != D3DDEVINFOID_TEXTURING) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memset(SAB_G2H(info_va), 0, size);
  g_eax = D3D_OK;
}

static void dev_PreLoad(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t surface_va = ARG(1);
  if (!host) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  if (surface_va) d3d_gl_preload(surface_va);
  g_eax = D3D_OK;
}

static void dev_Load(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t dst_va = ARG(1);
  uint32_t dst_point_va = ARG(2);
  uint32_t src_va = ARG(3);
  uint32_t src_rect_va = ARG(4);
  uint32_t flags = ARG(5);
  if (!host || !dst_va || !src_va || flags != 0) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  int32_t dst_x = 0, dst_y = 0;
  if (dst_point_va) {
    dst_x = (int32_t)sab_rd32(dst_point_va);
    dst_y = (int32_t)sab_rd32(dst_point_va + 4);
  }
  struct d3d_rect_g rect;
  const struct d3d_rect_g* rect_ptr = NULL;
  if (src_rect_va) {
    memcpy(&rect, SAB_G2H(src_rect_va), sizeof(rect));
    rect_ptr = &rect;
  }
  g_eax = d3d_gl_load(&host->state, dst_va, dst_x, dst_y, src_va, rect_ptr)
              ? D3D_OK
              : D3DERR_INVALIDPARAMS;
}

/* ── Device: state blocks ─────────────────────────────────────────────── */

static void dev_BeginStateBlock(void) {
  if (!get_device(ARG(0))) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  g_eax = D3D_OK;
}

static void dev_EndStateBlock(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t out_va = ARG(1);
  if (!host || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  int slot = -1;
  for (int i = 0; i < D3D_MAX_STATE_BLOCKS; ++i) {
    if (!g_blocks[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  g_blocks[slot].used = true;
  g_blocks[slot].state = host->state;
  write_guest_u32(out_va, (uint32_t)slot + 1);
  g_eax = D3D_OK;
}

static void dev_CreateStateBlock(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t out_va = ARG(2);
  if (!host || !out_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  int slot = -1;
  for (int i = 0; i < D3D_MAX_STATE_BLOCKS; ++i) {
    if (!g_blocks[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  g_blocks[slot].used = true;
  g_blocks[slot].state = host->state;
  write_guest_u32(out_va, (uint32_t)slot + 1);
  g_eax = D3D_OK;
}

static void dev_ApplyStateBlock(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t handle = ARG(1);
  if (!host || handle == 0 || handle > D3D_MAX_STATE_BLOCKS ||
      !g_blocks[handle - 1].used) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  uint32_t rt = host->state.render_target_va;
  uint32_t orig_rt = host->state.original_render_target_va;
  uint32_t tw = host->state.target_width;
  uint32_t th = host->state.target_height;
  host->state = g_blocks[handle - 1].state;
  host->state.render_target_va = rt;
  host->state.original_render_target_va = orig_rt;
  host->state.target_width = tw;
  host->state.target_height = th;
  g_eax = D3D_OK;
}

static void dev_CaptureStateBlock(void) {
  struct d3d_device_host* host = get_device(ARG(0));
  uint32_t handle = ARG(1);
  if (!host || handle == 0 || handle > D3D_MAX_STATE_BLOCKS ||
      !g_blocks[handle - 1].used) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  g_blocks[handle - 1].state = host->state;
  g_eax = D3D_OK;
}

static void dev_DeleteStateBlock(void) {
  uint32_t handle = ARG(1);
  if (handle == 0 || handle > D3D_MAX_STATE_BLOCKS ||
      !g_blocks[handle - 1].used) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  g_blocks[handle - 1].used = false;
  g_eax = D3D_OK;
}

/* ── Vertex buffer methods ────────────────────────────────────────────── */

static void vb_Lock(void) {
  struct d3d_vb_host* vb = get_vb(ARG(0));
  uint32_t data_out = ARG(2);
  uint32_t size_out = ARG(3);
  if (!vb) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  write_guest_u32(data_out, vb->data_va);
  write_guest_u32(size_out, vb->bytes);
  g_eax = D3D_OK;
}

static void vb_Unlock(void) {
  g_eax = get_vb(ARG(0)) ? D3D_OK : D3DERR_INVALIDPARAMS;
}

static void vb_GetVertexBufferDesc(void) {
  struct d3d_vb_host* vb = get_vb(ARG(0));
  uint32_t desc_va = ARG(1);
  if (!vb || !desc_va) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  memcpy(SAB_G2H(desc_va), &vb->desc, sizeof(vb->desc));
  g_eax = D3D_OK;
}

static void vb_Optimize(void) {
  g_eax = get_vb(ARG(0)) ? D3D_OK : D3DERR_INVALIDPARAMS;
}

static void vb_ProcessVertices(void) {
  struct d3d_vb_host* dst = get_vb(ARG(0));
  uint32_t op = ARG(1);
  uint32_t dst_index = ARG(2);
  uint32_t count = ARG(3);
  struct d3d_vb_host* src = get_vb(ARG(4));
  uint32_t src_index = ARG(5);
  struct d3d_device_host* device = get_device(ARG(6));
  if (!dst || !src || !device || dst_index > dst->desc.num_vertices ||
      count > dst->desc.num_vertices - dst_index ||
      src_index > src->desc.num_vertices ||
      count > src->desc.num_vertices - src_index) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  struct d3d_fvf_layout src_layout, dst_layout;
  if (!d3d_fvf_decode(src->desc.fvf, &src_layout) ||
      !d3d_fvf_decode(dst->desc.fvf, &dst_layout)) {
    g_eax = D3DERR_INVALIDVERTEXTYPE;
    return;
  }
  if ((op & D3DVOP_TRANSFORM) && dst_layout.position != D3D_POSITION_XYZRHW) {
    g_eax = D3DERR_INVALIDPARAMS;
    return;
  }
  if (op & D3DVOP_LIGHT) {
    sab_unimplemented("IDirect3DVertexBuffer7::ProcessVertices(D3DVOP_LIGHT)");
  }
  struct d3d_mat4 world_view, wvp;
  d3d_mat4_multiply(&world_view, &device->state.world[0], &device->state.view);
  d3d_mat4_multiply(&wvp, &world_view, &device->state.projection);

  for (uint32_t i = 0; i < count; ++i) {
    uint32_t src_va = src->data_va + (src_index + i) * src_layout.stride;
    uint32_t dst_va = dst->data_va + (dst_index + i) * dst_layout.stride;
    float pos[4] = {read_guest_float(src_va + src_layout.position_offset),
                    read_guest_float(src_va + src_layout.position_offset + 4),
                    read_guest_float(src_va + src_layout.position_offset + 8),
                    1.0f};
    float clip[4];
    d3d_mat4_transform(&wvp, pos, clip);
    float inv_w = clip[3] != 0.0f ? 1.0f / clip[3] : 1.0f;
    const struct d3d_viewport7_g* vp = &device->state.viewport;
    if (op & D3DVOP_TRANSFORM) {
      float sx = (clip[0] * inv_w + 1.0f) * 0.5f * (float)vp->width + (float)vp->x;
      float sy = (1.0f - clip[1] * inv_w) * 0.5f * (float)vp->height + (float)vp->y;
      float sz = vp->min_z + (clip[2] * inv_w) * (vp->max_z - vp->min_z);
      float rhw = inv_w;
      memcpy(SAB_G2H(dst_va + dst_layout.position_offset), &sx, 4);
      memcpy(SAB_G2H(dst_va + dst_layout.position_offset + 4), &sy, 4);
      memcpy(SAB_G2H(dst_va + dst_layout.position_offset + 8), &sz, 4);
      memcpy(SAB_G2H(dst_va + dst_layout.position_offset + 12), &rhw, 4);
    }
    if (dst_layout.has_diffuse && src_layout.has_diffuse) {
      sab_wr32(dst_va + dst_layout.diffuse_offset,
               sab_rd32(src_va + src_layout.diffuse_offset));
    }
    if (dst_layout.has_specular && src_layout.has_specular) {
      sab_wr32(dst_va + dst_layout.specular_offset,
               sab_rd32(src_va + src_layout.specular_offset));
    }
    uint32_t tex = dst_layout.tex_count < src_layout.tex_count
                       ? dst_layout.tex_count
                       : src_layout.tex_count;
    for (uint32_t t = 0; t < tex; ++t) {
      uint32_t n = dst_layout.tex_size[t] < src_layout.tex_size[t]
                       ? dst_layout.tex_size[t]
                       : src_layout.tex_size[t];
      for (uint32_t c = 0; c < n; ++c) {
        sab_wr32(dst_va + dst_layout.tex_offset[t] + c * 4,
                 sab_rd32(src_va + src_layout.tex_offset[t] + c * 4));
      }
    }
  }
  g_eax = D3D_OK;
}

static void vb_ProcessVerticesStrided(void) {
  sab_unimplemented("IDirect3DVertexBuffer7::ProcessVerticesStrided");
  g_eax = D3D_OK;
}
