#include <string.h>

#include "d3d_objects.h"
#include "d3d_types.h"
#include "d3d_vtable.h"
#include "sab/testsupport.h"
#include "tests/fake_gfx.h"

static const char* const k_d3d7_names[] = {
    "IDirect3D7::QueryInterface",
    "IDirect3D7::AddRef",
    "IDirect3D7::Release",
    "IDirect3D7::EnumDevices",
    "IDirect3D7::CreateDevice",
    "IDirect3D7::CreateVertexBuffer",
    "IDirect3D7::EnumZBufferFormats",
    "IDirect3D7::EvictManagedTextures",
};

static const char* const k_device_names[] = {
    "IDirect3DDevice7::QueryInterface",
    "IDirect3DDevice7::AddRef",
    "IDirect3DDevice7::Release",
    "IDirect3DDevice7::GetCaps",
    "IDirect3DDevice7::EnumTextureFormats",
    "IDirect3DDevice7::BeginScene",
    "IDirect3DDevice7::EndScene",
    "IDirect3DDevice7::GetDirect3D",
    "IDirect3DDevice7::SetRenderTarget",
    "IDirect3DDevice7::GetRenderTarget",
    "IDirect3DDevice7::Clear",
    "IDirect3DDevice7::SetTransform",
    "IDirect3DDevice7::GetTransform",
    "IDirect3DDevice7::SetViewport",
    "IDirect3DDevice7::MultiplyTransform",
    "IDirect3DDevice7::GetViewport",
    "IDirect3DDevice7::SetMaterial",
    "IDirect3DDevice7::GetMaterial",
    "IDirect3DDevice7::SetLight",
    "IDirect3DDevice7::GetLight",
    "IDirect3DDevice7::SetRenderState",
    "IDirect3DDevice7::GetRenderState",
    "IDirect3DDevice7::BeginStateBlock",
    "IDirect3DDevice7::EndStateBlock",
    "IDirect3DDevice7::PreLoad",
    "IDirect3DDevice7::DrawPrimitive",
    "IDirect3DDevice7::DrawIndexedPrimitive",
    "IDirect3DDevice7::SetClipStatus",
    "IDirect3DDevice7::GetClipStatus",
    "IDirect3DDevice7::DrawPrimitiveStrided",
    "IDirect3DDevice7::DrawIndexedPrimitiveStrided",
    "IDirect3DDevice7::DrawPrimitiveVB",
    "IDirect3DDevice7::DrawIndexedPrimitiveVB",
    "IDirect3DDevice7::ComputeSphereVisibility",
    "IDirect3DDevice7::GetTexture",
    "IDirect3DDevice7::SetTexture",
    "IDirect3DDevice7::GetTextureStageState",
    "IDirect3DDevice7::SetTextureStageState",
    "IDirect3DDevice7::ValidateDevice",
    "IDirect3DDevice7::ApplyStateBlock",
    "IDirect3DDevice7::CaptureStateBlock",
    "IDirect3DDevice7::DeleteStateBlock",
    "IDirect3DDevice7::CreateStateBlock",
    "IDirect3DDevice7::Load",
    "IDirect3DDevice7::LightEnable",
    "IDirect3DDevice7::GetLightEnable",
    "IDirect3DDevice7::SetClipPlane",
    "IDirect3DDevice7::GetClipPlane",
    "IDirect3DDevice7::GetInfo",
};

static const char* const k_vb_names[] = {
    "IDirect3DVertexBuffer7::QueryInterface",
    "IDirect3DVertexBuffer7::AddRef",
    "IDirect3DVertexBuffer7::Release",
    "IDirect3DVertexBuffer7::Lock",
    "IDirect3DVertexBuffer7::Unlock",
    "IDirect3DVertexBuffer7::ProcessVertices",
    "IDirect3DVertexBuffer7::GetVertexBufferDesc",
    "IDirect3DVertexBuffer7::Optimize",
    "IDirect3DVertexBuffer7::ProcessVerticesStrided",
};

static void write_guid(uint32_t va, const struct d3d_guid* guid) {
  memcpy(SAB_G2H(va), guid, sizeof(*guid));
}

static uint32_t g_enum_calls;
static uint8_t g_enum_desc[sizeof(struct d3d_devicedesc7_g)];
static uint32_t g_pf_calls;

static void enum_devices_callback(void) {
  uint32_t desc_va = ARG(2);
  memcpy(g_enum_desc, SAB_G2H(desc_va), sizeof(g_enum_desc));
  g_enum_calls++;
  g_eax = D3DENUMRET_OK;
}

static void enum_pixelformat_callback(void) {
  g_pf_calls++;
  g_eax = D3DENUMRET_OK;
}

int main(void) {
  sab_test_init();

  size_t count = 0;
  const struct sab_com_method* methods = d3d7_method_table(&count);
  SAB_CHECK(count == 8);
  const struct sab_com_method* dev_methods = d3d_device_method_table(&count);
  SAB_CHECK(count == 49);
  const struct sab_com_method* vb_methods = d3d_vb_method_table(&count);
  SAB_CHECK(count == 9);

  for (size_t i = 0; i < 8; ++i)
    SAB_CHECK(strcmp(methods[i].name, k_d3d7_names[i]) == 0);
  for (size_t i = 0; i < 49; ++i)
    SAB_CHECK(strcmp(dev_methods[i].name, k_device_names[i]) == 0);
  for (size_t i = 0; i < 9; ++i)
    SAB_CHECK(strcmp(vb_methods[i].name, k_vb_names[i]) == 0);

  SAB_CHECK(D3DDEV_QUERYINTERFACE == 0 && D3DDEV_ADDREF == 1 &&
            D3DDEV_RELEASE == 2 && D3DDEV_GETCAPS == 3 &&
            D3DDEV_DRAWPRIMITIVE == 25 && D3DDEV_GETINFO == 48);

  sab_register_d3d();
  uint32_t create_va = sab_lookup_export("SAB_D3D", "CreateDirect3D7", 0);
  SAB_CHECK(create_va != 0);
  uint32_t ddraw_va = sab_guest_alloc(16, 4);
  uint32_t out_va = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create_va, 2, ddraw_va, out_va) == 0);
  uint32_t d3d7 = sab_rd32(out_va);
  SAB_CHECK(d3d7 != 0);
  SAB_CHECK(sab_rd32(d3d7) != 0);
  for (uint32_t i = 0; i < D3D7_METHOD_COUNT; ++i) {
    SAB_CHECK(sab_rd32(sab_rd32(d3d7) + i * 4) != 0);
  }

  uint32_t guid_va = sab_guest_alloc(16, 4);
  uint32_t qi_out = sab_guest_alloc(4, 4);
  write_guid(guid_va, &IID_IDirect3D7);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_QUERYINTERFACE, 2, guid_va, qi_out) ==
            D3D_OK);
  SAB_CHECK(sab_rd32(qi_out) == d3d7);
  write_guid(guid_va, &IID_IDirect3DDevice7);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_QUERYINTERFACE, 2, guid_va, qi_out) ==
            SAB_E_NOINTERFACE);
  SAB_CHECK(sab_rd32(qi_out) == 0);

  uint32_t enum_cb = sab_register_host_fn("test_enum_devices", enum_devices_callback, 16);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_ENUMDEVICES, 2, enum_cb, 0) == D3D_OK);
  SAB_CHECK(g_enum_calls == 1);
  struct d3d_devicedesc7_g desc;
  memcpy(&desc, g_enum_desc, sizeof(desc));
  SAB_CHECK((desc.dev_caps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0);
  SAB_CHECK((desc.dev_caps & D3DDEVCAPS_HWRASTERIZATION) != 0);
  SAB_CHECK(desc.max_texture_width == 2048);
  SAB_CHECK(desc.max_texture_height == 2048);
  SAB_CHECK(desc.max_texture_blend_stages == 8);
  SAB_CHECK(desc.max_simultaneous_textures == 8);
  SAB_CHECK(desc.max_active_lights == 8);
  SAB_CHECK(d3d_guid_equal(&desc.device_guid, &IID_IDirect3DTnLHalDevice));

  uint32_t pf_cb = sab_register_host_fn("test_enum_format", enum_pixelformat_callback, 8);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_ENUMZBUFFERFORMATS, 3, guid_va, pf_cb, 0) ==
            D3D_OK);
  SAB_CHECK(g_pf_calls == 3);
  g_pf_calls = 0;

  struct sab_surface* target = fake_surface_add(
      0x00600000u, SAB_SURF_BACKBUFFER, SAB_FMT_RGB565, 640, 480);
  SAB_CHECK(target != NULL);
  write_guid(guid_va, &IID_IDirect3DTnLHalDevice);
  uint32_t device_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_CREATEDEVICE, 3, guid_va,
                              0x00600000u, device_out) == D3D_OK);
  uint32_t device = sab_rd32(device_out);
  SAB_CHECK(device != 0);

  uint32_t caps_va = sab_guest_alloc(sizeof(struct d3d_devicedesc7_g), 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETCAPS, 1, caps_va) == D3D_OK);
  memcpy(&desc, SAB_G2H(caps_va), sizeof(desc));
  SAB_CHECK((desc.dev_caps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0);
  SAB_CHECK((desc.vertex_processing_caps & D3DVTXPCAPS_TEXGEN) != 0);
  SAB_CHECK(desc.stencil_caps == D3DSTENCILCAPS_ALL);

  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENUMTEXTUREFORMATS, 2, pf_cb, 0) ==
            D3D_OK);
  SAB_CHECK(g_pf_calls >= 3);
  g_pf_calls = 0;

  uint32_t value_va = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETRENDERSTATE, 2, D3DRS_ZFUNC,
                              value_va) == D3D_OK);
  SAB_CHECK(sab_rd32(value_va) == D3DCMP_LESSEQUAL);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERSTATE, 2, D3DRS_ZFUNC,
                              D3DCMP_LESS) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETRENDERSTATE, 2, D3DRS_ZFUNC,
                              value_va) == D3D_OK);
  SAB_CHECK(sab_rd32(value_va) == D3DCMP_LESS);

  struct d3d_matrix_g identity;
  memset(&identity, 0, sizeof(identity));
  identity.m[0] = identity.m[5] = identity.m[10] = identity.m[15] = 1.0f;
  uint32_t matrix_va = sab_guest_alloc(sizeof(identity), 4);
  memcpy(SAB_G2H(matrix_va), &identity, sizeof(identity));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTRANSFORM, 2,
                              D3DTRANSFORMSTATE_WORLD, matrix_va) == D3D_OK);
  struct d3d_matrix_g fetched;
  uint32_t fetched_va = sab_guest_alloc(sizeof(fetched), 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETTRANSFORM, 2,
                              D3DTRANSFORMSTATE_WORLD, fetched_va) == D3D_OK);
  memcpy(&fetched, SAB_G2H(fetched_va), sizeof(fetched));
  SAB_CHECK(memcmp(&fetched, &identity, sizeof(identity)) == 0);

  uint32_t viewport_va = sab_guest_alloc(24, 4);
  struct d3d_viewport7_g vp = {0, 0, 640, 480, 0.0f, 1.0f};
  memcpy(SAB_G2H(viewport_va), &vp, sizeof(vp));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETVIEWPORT, 1, viewport_va) ==
            D3D_OK);
  struct d3d_viewport7_g got_vp;
  uint32_t got_vp_va = sab_guest_alloc(24, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETVIEWPORT, 1, got_vp_va) == D3D_OK);
  memcpy(&got_vp, SAB_G2H(got_vp_va), sizeof(got_vp));
  SAB_CHECK(memcmp(&got_vp, &vp, sizeof(vp)) == 0);

  struct d3d_vertexbufferdesc_g vb_desc = {
      sizeof(struct d3d_vertexbufferdesc_g), 0,
      D3DFVF_XYZ | D3DFVF_DIFFUSE, 4};
  uint32_t vb_desc_va = sab_guest_alloc(sizeof(vb_desc), 4);
  memcpy(SAB_G2H(vb_desc_va), &vb_desc, sizeof(vb_desc));
  uint32_t vb_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_CREATEVERTEXBUFFER, 3, vb_desc_va,
                              vb_out, 0) == D3D_OK);
  uint32_t vb = sab_rd32(vb_out);
  SAB_CHECK(vb != 0);
  uint32_t data_out = sab_guest_alloc(4, 4);
  uint32_t size_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(vb, D3DVB_LOCK, 3, 0, data_out, size_out) == D3D_OK);
  SAB_CHECK(sab_rd32(data_out) != 0);
  SAB_CHECK(sab_rd32(size_out) == 4 * 16);
  SAB_CHECK(sab_test_com_call(vb, D3DVB_UNLOCK, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);

  return 0;
}
