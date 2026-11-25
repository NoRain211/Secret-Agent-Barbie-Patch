#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "d3d_math.h"
#include "d3d_objects.h"
#include "d3d_types.h"
#include "d3d_vtable.h"
#include "sab/testsupport.h"
#include "tests/fake_gfx.h"

static uint32_t g_rt_iface = 0x00800000u;

struct tl_vertex {
  float x, y, z, rhw;
  uint32_t color;
};

static uint32_t get_state(uint32_t device, uint32_t state) {
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETRENDERSTATE, 2, state, out) ==
            D3D_OK);
  return sab_rd32(out);
}

static void set_state(uint32_t device, uint32_t state, uint32_t value) {
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERSTATE, 2, state, value) ==
            D3D_OK);
}

static uint32_t make_vb(uint32_t d3d7, uint32_t fvf, uint32_t count) {
  struct d3d_vertexbufferdesc_g desc = {
      sizeof(struct d3d_vertexbufferdesc_g), 0, fvf, count};
  uint32_t desc_va = sab_guest_alloc(sizeof(desc), 4);
  memcpy(SAB_G2H(desc_va), &desc, sizeof(desc));
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_CREATEVERTEXBUFFER, 3, desc_va, out,
                              0) == D3D_OK);
  uint32_t vb = sab_rd32(out);
  SAB_CHECK(vb != 0);
  return vb;
}

static uint32_t lock_vb(uint32_t vb) {
  uint32_t data_out = sab_guest_alloc(4, 4);
  uint32_t size_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(vb, D3DVB_LOCK, 3, 0, data_out, size_out) ==
            D3D_OK);
  return sab_rd32(data_out);
}

static void check_pixel(struct sab_surface* s, uint32_t x, uint32_t y,
                        uint8_t r, uint8_t g, uint8_t b) {
  uint8_t px[4];
  fake_surface_read_rgba(s, x, y, px);
  if (abs((int)px[0] - (int)r) > 3 || abs((int)px[1] - (int)g) > 3 ||
      abs((int)px[2] - (int)b) > 3) {
    sab_log("pixel (%u,%u) = %u,%u,%u expected %u,%u,%u", x, y, px[0], px[1],
            px[2], r, g, b);
    SAB_CHECK(0);
  }
}

static uint32_t g_pf_count;
static void count_pf_callback(void) {
  g_pf_count++;
  g_eax = D3DENUMRET_OK;
}

int main(void) {
  sab_test_init();
  if (!fake_gfx_init()) {
    fprintf(stderr, "device test: no GL 3.3 context, skipping\n");
    return 77;
  }
  struct sab_surface* rt = fake_surface_add(
      g_rt_iface, SAB_SURF_BACKBUFFER, SAB_FMT_ARGB8888, 64, 64);
  SAB_CHECK(rt != NULL);

  sab_register_d3d();
  uint32_t create_va = sab_lookup_export("SAB_D3D", "CreateDirect3D7", 0);
  uint32_t ddraw_va = sab_guest_alloc(16, 4);
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create_va, 2, ddraw_va, out) == D3D_OK);
  uint32_t d3d7 = sab_rd32(out);
  uint32_t guid_va = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(guid_va), &IID_IDirect3DTnLHalDevice,
         sizeof(IID_IDirect3DTnLHalDevice));
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_CREATEDEVICE, 3, guid_va, g_rt_iface,
                              out) == D3D_OK);
  uint32_t device = sab_rd32(out);
  SAB_CHECK(device != 0);
  set_state(device, D3DRS_ZENABLE, D3DZB_FALSE);
  set_state(device, D3DRS_LIGHTING, 0);
  set_state(device, D3DRS_CULLMODE, D3DCULL_NONE);
  set_state(device, D3DRS_ALPHABLENDENABLE, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_DISABLE) == D3D_OK);

  /* Z buffer formats: 16, 24 and 24+8 stencil. */
  uint32_t pf_cb = sab_register_host_fn("count_pf", count_pf_callback, 8);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_ENUMZBUFFERFORMATS, 3, guid_va, pf_cb,
                              0) == D3D_OK);
  SAB_CHECK(g_pf_count == 3);

  /* State blocks. */
  set_state(device, D3DRS_ZFUNC, D3DCMP_LESS);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSTATEBLOCK, 0) == D3D_OK);
  set_state(device, D3DRS_ZFUNC, D3DCMP_GREATER);
  set_state(device, D3DRS_CULLMODE, D3DCULL_NONE);
  uint32_t handle_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSTATEBLOCK, 1, handle_out) ==
            D3D_OK);
  uint32_t handle = sab_rd32(handle_out);
  SAB_CHECK(handle != 0);
  set_state(device, D3DRS_ZFUNC, D3DCMP_ALWAYS);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_APPLYSTATEBLOCK, 1, handle) ==
            D3D_OK);
  SAB_CHECK(get_state(device, D3DRS_ZFUNC) == D3DCMP_GREATER);
  set_state(device, D3DRS_ZFUNC, D3DCMP_NEVER);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CAPTURESTATEBLOCK, 1, handle) ==
            D3D_OK);
  set_state(device, D3DRS_ZFUNC, D3DCMP_ALWAYS);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_APPLYSTATEBLOCK, 1, handle) ==
            D3D_OK);
  SAB_CHECK(get_state(device, D3DRS_ZFUNC) == D3DCMP_NEVER);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DELETESTATEBLOCK, 1, handle) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_APPLYSTATEBLOCK, 1, handle) !=
            D3D_OK);

  /* Material and light round trips. */
  struct d3d_material7_g material;
  memset(&material, 0, sizeof(material));
  material.diffuse.r = 0.25f;
  material.diffuse.g = 0.5f;
  material.diffuse.b = 0.75f;
  material.diffuse.a = 1.0f;
  material.power = 12.0f;
  uint32_t material_va = sab_guest_alloc(sizeof(material), 4);
  memcpy(SAB_G2H(material_va), &material, sizeof(material));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETMATERIAL, 1, material_va) ==
            D3D_OK);
  uint32_t got_material_va = sab_guest_alloc(sizeof(material), 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETMATERIAL, 1, got_material_va) ==
            D3D_OK);
  SAB_CHECK(memcmp(&material, SAB_G2H(got_material_va), sizeof(material)) == 0);

  struct d3d_light7_g light;
  memset(&light, 0, sizeof(light));
  light.type = D3DLIGHT_SPOT;
  light.diffuse.r = 1.0f;
  light.position.x = 1.0f;
  light.direction.z = -1.0f;
  light.range = 50.0f;
  light.theta = 0.5f;
  light.phi = 1.0f;
  light.attenuation0 = 1.0f;
  uint32_t light_va = sab_guest_alloc(sizeof(light), 4);
  memcpy(SAB_G2H(light_va), &light, sizeof(light));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETLIGHT, 2, 3, light_va) == D3D_OK);
  uint32_t got_light_va = sab_guest_alloc(sizeof(light), 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETLIGHT, 2, 3, got_light_va) ==
            D3D_OK);
  SAB_CHECK(memcmp(&light, SAB_G2H(got_light_va), sizeof(light)) == 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_LIGHTENABLE, 2, 3, 1) == D3D_OK);
  uint32_t enabled_va = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETLIGHTENABLE, 2, 3,
                              enabled_va) == D3D_OK);
  SAB_CHECK(sab_rd32(enabled_va) == 1);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_LIGHTENABLE, 2, 3, 0) == D3D_OK);

  /* MultiplyTransform: current = current * scale. */
  struct d3d_mat4 shear;
  d3d_mat4_identity(&shear);
  shear.m[1] = 2.0f;
  uint32_t shear_va = sab_guest_alloc(64, 4);
  memcpy(SAB_G2H(shear_va), shear.m, sizeof(shear.m));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTRANSFORM, 2,
                              D3DTRANSFORMSTATE_WORLD, shear_va) == D3D_OK);
  struct d3d_mat4 scale;
  memset(&scale, 0, sizeof(scale));
  scale.m[0] = 1.0f;
  scale.m[5] = 2.0f;
  scale.m[10] = 3.0f;
  scale.m[15] = 1.0f;
  uint32_t scale_va = sab_guest_alloc(64, 4);
  memcpy(SAB_G2H(scale_va), scale.m, sizeof(scale.m));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_MULTIPLYTRANSFORM, 2,
                              D3DTRANSFORMSTATE_WORLD, scale_va) == D3D_OK);
  struct d3d_mat4 got, expected;
  uint32_t got_va = sab_guest_alloc(64, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETTRANSFORM, 2,
                              D3DTRANSFORMSTATE_WORLD, got_va) == D3D_OK);
  memcpy(got.m, SAB_G2H(got_va), sizeof(got.m));
  d3d_mat4_multiply(&expected, &shear, &scale);
  for (int i = 0; i < 16; ++i)
    SAB_CHECK(fabsf(got.m[i] - expected.m[i]) < 1e-5f);

  /* Reset the world matrix. */
  struct d3d_mat4 identity;
  d3d_mat4_identity(&identity);
  uint32_t identity_va = sab_guest_alloc(64, 4);
  memcpy(SAB_G2H(identity_va), identity.m, sizeof(identity.m));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTRANSFORM, 2,
                              D3DTRANSFORMSTATE_WORLD, identity_va) == D3D_OK);

  /* Strided draw: separate position and colour arrays. */
  struct {
    float x, y, z, pad;
  } strided_pos[3] = {
      {-1, 1, 0.25f, 0}, {0, 1, 0.25f, 0}, {-1, 0, 0.25f, 0}};
  struct {
    uint32_t color, pad;
  } strided_color[3] = {{0xFFFF0000u, 0}, {0xFFFF0000u, 0},
                        {0xFFFF0000u, 0}};
  uint32_t strided_pos_va = sab_guest_alloc(sizeof(strided_pos), 4);
  uint32_t strided_color_va = sab_guest_alloc(sizeof(strided_color), 4);
  memcpy(SAB_G2H(strided_pos_va), strided_pos, sizeof(strided_pos));
  memcpy(SAB_G2H(strided_color_va), strided_color, sizeof(strided_color));
  struct d3d_drawprimstrided_g strided;
  memset(&strided, 0, sizeof(strided));
  strided.position.data = strided_pos_va;
  strided.position.stride = sizeof(strided_pos[0]);
  strided.diffuse.data = strided_color_va;
  strided.diffuse.stride = sizeof(strided_color[0]);
  uint32_t strided_va = sab_guest_alloc(sizeof(strided), 4);
  memcpy(SAB_G2H(strided_va), &strided, sizeof(strided));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CLEAR, 6, 0, 0, D3DCLEAR_TARGET,
                              0xFF000000u, 0x3F800000u, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVESTRIDED, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZ | D3DFVF_DIFFUSE, strided_va, 3, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0);

  /* Clip plane round trip. */
  float planes[2][4] = {{1, 0, 0, 5}, {0, 1, 0, -2}};
  uint32_t set_plane_va = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(set_plane_va), planes[0], sizeof(planes[0]));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETCLIPPLANE, 2, 1, set_plane_va) ==
            D3D_OK);
  uint32_t get_plane_va = sab_guest_alloc(16, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETCLIPPLANE, 2, 1, get_plane_va) ==
            D3D_OK);
  SAB_CHECK(memcmp(planes[0], SAB_G2H(get_plane_va), sizeof(planes[0])) == 0);

  /* Vertex buffer lock, ProcessVertices, and both VB draw paths. */
  uint32_t src_vb = make_vb(d3d7, D3DFVF_XYZ | D3DFVF_DIFFUSE, 4);
  struct {
    float x, y, z;
    uint32_t color;
  } src[4] = {
      {-1, 1, 0.25f, 0xFFFF0000u},
      {0, 1, 0.25f, 0xFFFF0000u},
      {-1, 0, 0.25f, 0xFFFF0000u},
      {1, -1, 0.25f, 0xFFFF0000u}};
  uint32_t src_data = lock_vb(src_vb);
  memcpy(SAB_G2H(src_data), src, sizeof(src));
  SAB_CHECK(sab_test_com_call(src_vb, D3DVB_UNLOCK, 0) == D3D_OK);

  uint32_t dst_vb = make_vb(d3d7, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, 4);
  SAB_CHECK(sab_test_com_call(dst_vb, D3DVB_PROCESSVERTICES, 7,
                              D3DVOP_TRANSFORM, 0, 4, src_vb, 0, device, 0) ==
            D3D_OK);
  uint32_t dst_data = lock_vb(dst_vb);
  struct {
    float x, y, z, rhw;
    uint32_t color;
  } dst[4];
  memcpy(dst, SAB_G2H(dst_data), sizeof(dst));
  SAB_CHECK(fabsf(dst[0].x - 0.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[0].y - 0.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[1].x - 32.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[1].y - 0.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[2].x - 0.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[2].y - 32.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[3].x - 64.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[3].y - 64.0f) < 1e-4f);
  SAB_CHECK(fabsf(dst[0].z - 0.25f) < 1e-4f);
  SAB_CHECK(fabsf(dst[0].rhw - 1.0f) < 1e-4f);
  SAB_CHECK(dst[0].color == 0xFFFF0000u);
  SAB_CHECK(sab_test_com_call(dst_vb, D3DVB_UNLOCK, 0) == D3D_OK);

  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CLEAR, 6, 0, 0, D3DCLEAR_TARGET,
                              0xFF000000u, 0x3F800000u, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVEVB, 5,
                              D3DPT_TRIANGLELIST, src_vb, 0, 3, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0);

  uint16_t indices[3] = {0, 1, 2};
  uint32_t indices_va = sab_guest_alloc(sizeof(indices), 4);
  memcpy(SAB_G2H(indices_va), indices, sizeof(indices));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CLEAR, 6, 0, 0, D3DCLEAR_TARGET,
                              0xFF000000u, 0x3F800000u, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWINDEXEDPRIMITIVEVB, 7,
                              D3DPT_TRIANGLELIST, src_vb, 0, 4, indices_va, 3,
                              0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0);

  struct d3d_vertexbufferdesc_g desc;
  uint32_t desc_out = sab_guest_alloc(sizeof(desc), 4);
  SAB_CHECK(sab_test_com_call(src_vb, D3DVB_GETVERTEXBUFFERDESC, 1, desc_out) ==
            D3D_OK);
  memcpy(&desc, SAB_G2H(desc_out), sizeof(desc));
  SAB_CHECK(desc.fvf == (D3DFVF_XYZ | D3DFVF_DIFFUSE));
  SAB_CHECK(desc.num_vertices == 4);
  SAB_CHECK(sab_test_com_call(src_vb, D3DVB_OPTIMIZE, 2, device, 0) == D3D_OK);

  /* Load copies/converts pixels between surfaces. */
  struct sab_surface* src_tex = fake_surface_add(
      0x00800100u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  struct sab_surface* dst_tex = fake_surface_add(
      0x00800101u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  SAB_CHECK(src_tex && dst_tex);
  for (uint32_t y = 0; y < 8; ++y)
    for (uint32_t x = 0; x < 8; ++x) {
      uint32_t red = 0xFFFF0000u;
      memcpy(src_tex->pixels + y * src_tex->pitch + x * 4, &red, 4);
    }
  struct d3d_rect_g src_rect = {0, 0, 4, 4};
  uint32_t src_rect_va = sab_guest_alloc(sizeof(src_rect), 4);
  memcpy(SAB_G2H(src_rect_va), &src_rect, sizeof(src_rect));
  struct {
    int32_t x, y;
  } point = {2, 2};
  uint32_t point_va = sab_guest_alloc(sizeof(point), 4);
  memcpy(SAB_G2H(point_va), &point, sizeof(point));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_LOAD, 5, 0x00800101u, point_va,
                              0x00800100u, src_rect_va, 0) == D3D_OK);
  check_pixel(dst_tex, 2, 2, 255, 0, 0);
  check_pixel(dst_tex, 0, 0, 0, 0, 0);
  check_pixel(dst_tex, 5, 5, 255, 0, 0);
  check_pixel(dst_tex, 6, 6, 0, 0, 0);

  /* Texture and render-target getters. */
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 0, 0x00800100u) ==
            D3D_OK);
  uint32_t texture_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETTEXTURE, 2, 0, texture_out) ==
            D3D_OK);
  SAB_CHECK(sab_rd32(texture_out) == 0x00800100u);
  struct sab_surface* rt2 = fake_surface_add(
      0x00800200u, SAB_SURF_OFFSCREEN, SAB_FMT_RGB565, 32, 32);
  SAB_CHECK(rt2 != NULL);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, 0x00800200u,
                              0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETRENDERTARGET, 1, texture_out) ==
            D3D_OK);
  SAB_CHECK(sab_rd32(texture_out) == 0x00800200u);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, 0, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETRENDERTARGET, 1, texture_out) ==
            D3D_OK);
  SAB_CHECK(sab_rd32(texture_out) == g_rt_iface);

  /* ValidateDevice, GetInfo and sphere visibility. */
  SAB_CHECK(sab_test_com_call(device, D3DDEV_VALIDATEDEVICE, 1, texture_out) ==
            D3D_OK);
  SAB_CHECK(sab_rd32(texture_out) == 1);
  uint32_t info_va = sab_guest_alloc(16, 4);
  memset(SAB_G2H(info_va), 0xAA, 16);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_GETINFO, 3,
                              D3DDEVINFOID_TEXTURING, info_va, 16) == D3D_OK);
  for (int i = 0; i < 16; ++i) SAB_CHECK(sab_rd8(info_va + (uint32_t)i) == 0);

  float centers[9] = {0, 0, 0.5f, 2, 0, 0.5f, 1, 0, 0.5f};
  float radii[3] = {0.1f, 0.1f, 0.2f};
  uint32_t centers_va = sab_guest_alloc(sizeof(centers), 4);
  uint32_t radii_va = sab_guest_alloc(sizeof(radii), 4);
  uint32_t spheres_va = sab_guest_alloc(12, 4);
  memcpy(SAB_G2H(centers_va), centers, sizeof(centers));
  memcpy(SAB_G2H(radii_va), radii, sizeof(radii));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_COMPUTESPHEREVISIBILITY, 5,
                              centers_va, radii_va, 3, 0, spheres_va) == D3D_OK);
  SAB_CHECK((sab_rd32(spheres_va) & D3DVIS_MASK_FRUSTUM) ==
            D3DVIS_INSIDE_FRUSTUM);
  SAB_CHECK((sab_rd32(spheres_va + 4) & D3DVIS_MASK_FRUSTUM) ==
            D3DVIS_OUTSIDE_FRUSTUM);
  SAB_CHECK((sab_rd32(spheres_va + 8) & D3DVIS_MASK_FRUSTUM) ==
            D3DVIS_INTERSECT_FRUSTUM);

  /* Stencil: mark x<32, then draw only where the stencil is set. */
  struct sab_surface* srt = fake_surface_add(
      0x00800300u, SAB_SURF_OFFSCREEN, SAB_FMT_ARGB8888, 64, 64);
  struct sab_surface* szt = fake_surface_add(
      0x00800301u, SAB_SURF_ZBUFFER, SAB_FMT_Z24S8, 64, 64);
  SAB_CHECK(srt && szt);
  srt->attached_z = szt;
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, 0x00800300u,
                              0) == D3D_OK);
  set_state(device, D3DRS_STENCILENABLE, 1);
  set_state(device, D3DRS_STENCILFUNC, D3DCMP_ALWAYS);
  set_state(device, D3DRS_STENCILREF, 1);
  set_state(device, D3DRS_STENCILMASK, 0xFF);
  set_state(device, D3DRS_STENCILWRITEMASK, 0xFF);
  set_state(device, D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
  set_state(device, D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
  set_state(device, D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
  struct tl_vertex mark[6];
  for (int i = 0; i < 6; ++i) {
    mark[i].x = (i == 1 || i == 3 || i == 4) ? 32.0f : 0.0f;
    mark[i].y = (i == 2 || i == 4 || i == 5) ? 64.0f : 0.0f;
    mark[i].z = 0.5f;
    mark[i].rhw = 1.0f;
    mark[i].color = 0xFFFF0000u;
  }
  uint32_t mark_va = sab_guest_alloc(sizeof(mark), 4);
  memcpy(SAB_G2H(mark_va), mark, sizeof(mark));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CLEAR, 6, 0, 0,
                              D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER |
                                  D3DCLEAR_STENCIL,
                              0xFF000000u, 0x3F800000u, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, mark_va, 6, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);

  set_state(device, D3DRS_STENCILFUNC, D3DCMP_EQUAL);
  set_state(device, D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
  struct tl_vertex cover[6];
  for (int i = 0; i < 6; ++i) {
    cover[i].x = (i == 1 || i == 3 || i == 4) ? 48.0f : 16.0f;
    cover[i].y = (i == 2 || i == 4 || i == 5) ? 64.0f : 0.0f;
    cover[i].z = 0.5f;
    cover[i].rhw = 1.0f;
    cover[i].color = 0xFF00FF00u;
  }
  uint32_t cover_va = sab_guest_alloc(sizeof(cover), 4);
  memcpy(SAB_G2H(cover_va), cover, sizeof(cover));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, cover_va, 6, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(srt);
  check_pixel(srt, 24, 32, 0, 255, 0);
  check_pixel(srt, 40, 32, 0, 0, 0);
  set_state(device, D3DRS_STENCILENABLE, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, g_rt_iface, 0) ==
            D3D_OK);

  /* Depth test: nearer wins and a later farther draw is rejected. */
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, 0x00800300u,
                              0) == D3D_OK);
  set_state(device, D3DRS_ZENABLE, D3DZB_TRUE);
  set_state(device, D3DRS_ZWRITEENABLE, 1);
  set_state(device, D3DRS_ZFUNC, D3DCMP_LESS);
  struct tl_vertex far_quad[6];
  for (int i = 0; i < 6; ++i) {
    far_quad[i].x = (i == 1 || i == 3 || i == 4) ? 64.0f : 0.0f;
    far_quad[i].y = (i == 2 || i == 4 || i == 5) ? 64.0f : 0.0f;
    far_quad[i].z = 0.75f;
    far_quad[i].rhw = 1.0f;
    far_quad[i].color = 0xFFFF0000u;
  }
  struct tl_vertex near_quad[6];
  for (int i = 0; i < 6; ++i) {
    near_quad[i].x = (i == 1 || i == 3 || i == 4) ? 48.0f : 16.0f;
    near_quad[i].y = (i == 2 || i == 4 || i == 5) ? 48.0f : 16.0f;
    near_quad[i].z = 0.25f;
    near_quad[i].rhw = 1.0f;
    near_quad[i].color = 0xFF00FF00u;
  }
  struct tl_vertex late_quad[6];
  for (int i = 0; i < 6; ++i) {
    late_quad[i] = near_quad[i];
    late_quad[i].z = 0.9f;
    late_quad[i].color = 0xFF0000FFu;
  }
  uint32_t far_va = sab_guest_alloc(sizeof(far_quad), 4);
  uint32_t near_va = sab_guest_alloc(sizeof(near_quad), 4);
  uint32_t late_va = sab_guest_alloc(sizeof(late_quad), 4);
  memcpy(SAB_G2H(far_va), far_quad, sizeof(far_quad));
  memcpy(SAB_G2H(near_va), near_quad, sizeof(near_quad));
  memcpy(SAB_G2H(late_va), late_quad, sizeof(late_quad));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CLEAR, 6, 0, 0,
                              D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER,
                              0xFF000000u, 0x3F800000u, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, far_va, 6, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, near_va, 6, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, late_va, 6, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(srt);
  check_pixel(srt, 32, 32, 0, 255, 0);
  check_pixel(srt, 8, 8, 255, 0, 0);
  set_state(device, D3DRS_ZENABLE, D3DZB_FALSE);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, g_rt_iface, 0) ==
            D3D_OK);

  /* An invalid viewport is rejected. */
  struct d3d_viewport7_g bad = {0, 0, 0, 0, 0.0f, 1.0f};
  uint32_t bad_va = sab_guest_alloc(sizeof(bad), 4);
  memcpy(SAB_G2H(bad_va), &bad, sizeof(bad));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETVIEWPORT, 1, bad_va) != D3D_OK);

  fake_gfx_shutdown();
  return 0;
}
