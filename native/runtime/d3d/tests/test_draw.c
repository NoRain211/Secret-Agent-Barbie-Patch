#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d_math.h"
#include "d3d_objects.h"
#include "d3d_types.h"
#include "d3d_vtable.h"
#include "sab/testsupport.h"
#include "tests/fake_gfx.h"

struct tl_vertex {
  float x, y, z, rhw;
  uint32_t color;
};

struct tl_textured_vertex {
  float x, y, z, rhw;
  uint32_t color;
  float u, v;
};

static uint32_t g_rt_iface = 0x00700000u;

static uint32_t create_device(uint32_t d3d7, uint32_t rt_iface,
                              uint32_t guid_va) {
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(d3d7, D3D7_CREATEDEVICE, 3, guid_va, rt_iface,
                              out) == D3D_OK);
  uint32_t device = sab_rd32(out);
  SAB_CHECK(device != 0);
  return device;
}

static void set_state(uint32_t device, uint32_t state, uint32_t value) {
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERSTATE, 2, state, value) ==
            D3D_OK);
}

static void clear_target(uint32_t device, uint32_t color, uint32_t count,
                         uint32_t rects) {
  SAB_CHECK(sab_test_com_call(device, D3DDEV_CLEAR, 6, count, rects,
                              D3DCLEAR_TARGET, color, 0x3F800000u, 0) == D3D_OK);
}

static void check_pixel(struct sab_surface* s, uint32_t x, uint32_t y,
                        uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                        uint8_t tolerance) {
  uint8_t px[4];
  fake_surface_read_rgba(s, x, y, px);
  if (abs((int)px[0] - (int)r) > tolerance ||
      abs((int)px[1] - (int)g) > tolerance ||
      abs((int)px[2] - (int)b) > tolerance ||
      abs((int)px[3] - (int)a) > tolerance) {
    sab_log("pixel (%u,%u) = %u,%u,%u,%u, expected %u,%u,%u,%u", x, y, px[0],
            px[1], px[2], px[3], r, g, b, a);
    SAB_CHECK(0);
  }
}


static uint32_t fbits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}

static void set_matrix(uint32_t device, uint32_t state,
                       const float matrix[16]) {
  uint32_t va = sab_guest_alloc(16 * sizeof(float), 4);
  memcpy(SAB_G2H(va), matrix, 16 * sizeof(float));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTRANSFORM, 2, state, va) ==
            D3D_OK);
}

static void set_viewport(uint32_t device, uint32_t x, uint32_t y, uint32_t w,
                         uint32_t h) {
  struct d3d_viewport7_g vp = {x, y, w, h, 0.0f, 1.0f};
  uint32_t va = sab_guest_alloc(sizeof(vp), 4);
  memcpy(SAB_G2H(va), &vp, sizeof(vp));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETVIEWPORT, 1, va) == D3D_OK);
}

static void set_material_rgba(uint32_t device, const float diffuse[4],
                              const float ambient[4], const float specular[4],
                              const float emissive[4], float power) {
  struct d3d_material7_g mat;
  memset(&mat, 0, sizeof(mat));
  memcpy(&mat.diffuse, diffuse, sizeof(mat.diffuse));
  memcpy(&mat.ambient, ambient, sizeof(mat.ambient));
  memcpy(&mat.specular, specular, sizeof(mat.specular));
  memcpy(&mat.emissive, emissive, sizeof(mat.emissive));
  mat.power = power;
  uint32_t va = sab_guest_alloc(sizeof(mat), 4);
  memcpy(SAB_G2H(va), &mat, sizeof(mat));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETMATERIAL, 1, va) == D3D_OK);
}

static void set_directional_light(uint32_t device, uint32_t index,
                                  const float direction[3],
                                  const float diffuse[4],
                                  const float specular[4]) {
  struct d3d_light7_g light;
  memset(&light, 0, sizeof(light));
  light.type = D3DLIGHT_DIRECTIONAL;
  memcpy(&light.direction, direction, sizeof(light.direction));
  memcpy(&light.diffuse, diffuse, sizeof(light.diffuse));
  memcpy(&light.specular, specular, sizeof(light.specular));
  light.attenuation0 = 0.0f;
  light.attenuation1 = 1.0f;
  light.attenuation2 = 0.0f;
  uint32_t va = sab_guest_alloc(sizeof(light), 4);
  memcpy(SAB_G2H(va), &light, sizeof(light));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETLIGHT, 2, index, va) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_LIGHTENABLE, 2, index, 1) ==
            D3D_OK);
}

struct xyz_color_vertex {
  float x, y, z;
  uint32_t color;
};

struct xyz_normal_vertex {
  float x, y, z;
  float nx, ny, nz;
};

static void draw_xyz_color(uint32_t device, const struct xyz_color_vertex* v,
                           uint32_t count) {
  uint32_t va = sab_guest_alloc(count * sizeof(*v), 4);
  memcpy(SAB_G2H(va), v, count * sizeof(*v));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE,
                              va, count, 0) == D3D_OK);
}

static void draw_xyz_normal(uint32_t device, const struct xyz_normal_vertex* v,
                            uint32_t count) {
  uint32_t va = sab_guest_alloc(count * sizeof(*v), 4);
  memcpy(SAB_G2H(va), v, count * sizeof(*v));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_NORMAL,
                              va, count, 0) == D3D_OK);
}

static void reset_common_state(uint32_t device) {
  set_state(device, D3DRS_LIGHTING, 0);
  set_state(device, D3DRS_ZENABLE, D3DZB_FALSE);
  set_state(device, D3DRS_CULLMODE, D3DCULL_NONE);
  set_state(device, D3DRS_ALPHABLENDENABLE, 0);
  set_state(device, D3DRS_ALPHATESTENABLE, 0);
  set_state(device, D3DRS_FOGENABLE, 0);
  set_state(device, D3DRS_CLIPPLANEENABLE, 0);
  set_state(device, D3DRS_SPECULARENABLE, 0);
  set_state(device, D3DRS_COLORVERTEX, 0);
  set_state(device, D3DRS_COLORKEYENABLE, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_COLOROP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_ALPHAOP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 0, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 1, 0) == D3D_OK);
  set_viewport(device, 0, 0, 64, 64);
}

static void draw_quad_tl(uint32_t device, uint32_t vertices_va,
                         uint32_t vertex_count) {
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, vertices_va,
                              vertex_count, 0) == D3D_OK);
}

int main(void) {
  sab_test_init();
  if (!fake_gfx_init()) {
    fprintf(stderr, "draw test: no GL 3.3 context, skipping\n");
    return 77;
  }

  struct sab_surface* rt = fake_surface_add(
      g_rt_iface, SAB_SURF_BACKBUFFER, SAB_FMT_ARGB8888, 64, 64);
  SAB_CHECK(rt != NULL);
  struct sab_surface* z = fake_surface_add(
      0x00700100u, SAB_SURF_ZBUFFER, SAB_FMT_Z16, 64, 64);
  SAB_CHECK(z != NULL);
  rt->attached_z = z;

  sab_register_d3d();
  uint32_t create_va = sab_lookup_export("SAB_D3D", "CreateDirect3D7", 0);
  uint32_t ddraw_va = sab_guest_alloc(16, 4);
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create_va, 2, ddraw_va, out) == D3D_OK);
  uint32_t d3d7 = sab_rd32(out);
  SAB_CHECK(d3d7 != 0);
  uint32_t guid_va = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(guid_va), &IID_IDirect3DTnLHalDevice,
         sizeof(IID_IDirect3DTnLHalDevice));
  uint32_t device = create_device(d3d7, g_rt_iface, guid_va);

  set_state(device, D3DRS_LIGHTING, 0);
  set_state(device, D3DRS_ZENABLE, D3DZB_FALSE);
  set_state(device, D3DRS_CULLMODE, D3DCULL_NONE);
  set_state(device, D3DRS_ALPHABLENDENABLE, 0);
  set_state(device, D3DRS_FOGENABLE, 0);
  set_state(device, D3DRS_TEXTUREFACTOR, 0xFFFFFFFFu);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_DISABLE) == D3D_OK);

  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);

  /* Two triangles covering the 16x16 top-left square, red. */
  struct tl_vertex quad[6] = {
      {0, 0, 0.5f, 1, 0xFFFF0000u},   {16, 0, 0.5f, 1, 0xFFFF0000u},
      {0, 16, 0.5f, 1, 0xFFFF0000u},  {16, 0, 0.5f, 1, 0xFFFF0000u},
      {16, 16, 0.5f, 1, 0xFFFF0000u}, {0, 16, 0.5f, 1, 0xFFFF0000u}};
  uint32_t quad_va = sab_guest_alloc(sizeof(quad), 4);
  memcpy(SAB_G2H(quad_va), quad, sizeof(quad));
  draw_quad_tl(device, quad_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);

  sab_surface_download(rt);
  check_pixel(rt, 1, 1, 255, 0, 0, 255, 2);
  check_pixel(rt, 8, 8, 255, 0, 0, 255, 2);
  check_pixel(rt, 15, 15, 255, 0, 0, 255, 2);
  check_pixel(rt, 20, 8, 0, 0, 0, 255, 2);
  check_pixel(rt, 8, 20, 0, 0, 0, 255, 2);

  /* Indexed draw of a blue quad in the middle. */
  struct tl_vertex ib_vertices[4] = {
      {20, 20, 0.5f, 1, 0xFF0000FFu},
      {44, 20, 0.5f, 1, 0xFF0000FFu},
      {20, 44, 0.5f, 1, 0xFF0000FFu},
      {44, 44, 0.5f, 1, 0xFF0000FFu}};
  uint16_t ib_indices[6] = {0, 1, 2, 1, 3, 2};
  uint32_t ib_vertices_va = sab_guest_alloc(sizeof(ib_vertices), 4);
  uint32_t ib_indices_va = sab_guest_alloc(sizeof(ib_indices), 4);
  memcpy(SAB_G2H(ib_vertices_va), ib_vertices, sizeof(ib_vertices));
  memcpy(SAB_G2H(ib_indices_va), ib_indices, sizeof(ib_indices));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWINDEXEDPRIMITIVE, 7,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, ib_vertices_va,
                              4, ib_indices_va, 6, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 32, 32, 0, 0, 255, 255, 2);
  check_pixel(rt, 5, 5, 255, 0, 0, 255, 2);

  /* Textured quad: a solid green 8x8 texture with modulation. */
  struct sab_surface* tex = fake_surface_add(
      0x00700200u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  SAB_CHECK(tex != NULL);
  for (uint32_t y = 0; y < 8; ++y) {
    for (uint32_t x = 0; x < 8; ++x) {
      uint32_t green = 0xFF00FF00u;
      memcpy(tex->pixels + y * tex->pitch + x * 4, &green, 4);
    }
  }
  tex->sync = SAB_SYNC_CPU_NEWER;
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 0, 0x00700200u) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_MODULATE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLORARG2, D3DTA_CURRENT) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAARG1, D3DTA_TEXTURE) == D3D_OK);
  struct tl_textured_vertex tquad[6] = {
      {0, 0, 0.5f, 1, 0xFFFFFFFFu, 0, 0},
      {16, 0, 0.5f, 1, 0xFFFFFFFFu, 1, 0},
      {0, 16, 0.5f, 1, 0xFFFFFFFFu, 0, 1},
      {16, 0, 0.5f, 1, 0xFFFFFFFFu, 1, 0},
      {16, 16, 0.5f, 1, 0xFFFFFFFFu, 1, 1},
      {0, 16, 0.5f, 1, 0xFFFFFFFFu, 0, 1}};
  uint32_t tquad_va = sab_guest_alloc(sizeof(tquad), 4);
  memcpy(SAB_G2H(tquad_va), tquad, sizeof(tquad));
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1,
                              tquad_va, 6, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 0, 255, 0, 255, 2);
  check_pixel(rt, 30, 30, 0, 0, 0, 255, 2);

  /* Back to untextured vertex colours. */
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_DISABLE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_DISABLE) == D3D_OK);

  /* Rectangle clear. */
  struct d3d_rect_g rect = {0, 0, 10, 10};
  uint32_t rect_va = sab_guest_alloc(sizeof(rect), 4);
  memcpy(SAB_G2H(rect_va), &rect, sizeof(rect));
  clear_target(device, 0xFF000000u, 0, 0);
  clear_target(device, 0xFFFFFFFFu, 1, rect_va);
  sab_surface_download(rt);
  check_pixel(rt, 5, 5, 255, 255, 255, 255, 2);
  check_pixel(rt, 20, 20, 0, 0, 0, 255, 2);

  /* Alpha test: alpha 0.2 versus reference 0.5 discards, reference 0.1
   * passes. */
  struct tl_vertex alpha_quad[6];
  for (int i = 0; i < 6; ++i) {
    alpha_quad[i].x = (i == 1 || i == 3 || i == 4) ? 16.0f : 0.0f;
    alpha_quad[i].y = (i == 2 || i == 4 || i == 5) ? 16.0f : 0.0f;
    alpha_quad[i].z = 0.5f;
    alpha_quad[i].rhw = 1.0f;
    alpha_quad[i].color = 0x33FF0000u; /* 51/255 alpha */
  }
  uint32_t alpha_va = sab_guest_alloc(sizeof(alpha_quad), 4);
  memcpy(SAB_G2H(alpha_va), alpha_quad, sizeof(alpha_quad));
  set_state(device, D3DRS_ALPHATESTENABLE, 1);
  set_state(device, D3DRS_ALPHAFUNC, D3DCMP_GREATER);
  set_state(device, D3DRS_ALPHAREF, 128);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, alpha_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 0, 0, 0, 255, 2);
  set_state(device, D3DRS_ALPHAREF, 10);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, alpha_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0, 51, 3);
  set_state(device, D3DRS_ALPHATESTENABLE, 0);

  /* A second render target must receive its own draws. */
  struct sab_surface* rt2 = fake_surface_add(
      0x00700300u, SAB_SURF_OFFSCREEN, SAB_FMT_RGB565, 32, 32);
  SAB_CHECK(rt2 != NULL);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, 0x00700300u,
                              0) == D3D_OK);
  clear_target(device, 0xFF00FF00u, 0, 0);
  sab_surface_download(rt2);
  check_pixel(rt2, 16, 16, 0, 255, 0, 255, 4);
  check_pixel(rt, 8, 8, 255, 0, 0, 51, 3);


  /* Back to the main target for the remaining feature tests. */
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETRENDERTARGET, 2, g_rt_iface, 0) ==
            D3D_OK);
  reset_common_state(device);

  /* A full-screen pre-transformed quad must cover the last row and column
   * as well (the D3D7 rasteriser's half-pixel adjustment is absorbed by
   * GL's sample positions). */
  struct tl_vertex fullscreen[6];
  for (int i = 0; i < 6; ++i) {
    fullscreen[i].x = (i == 1 || i == 3 || i == 4) ? 64.0f : 0.0f;
    fullscreen[i].y = (i == 2 || i == 4 || i == 5) ? 64.0f : 0.0f;
    fullscreen[i].z = 0.5f;
    fullscreen[i].rhw = 1.0f;
    fullscreen[i].color = 0xFFFF0000u;
  }
  uint32_t fullscreen_va = sab_guest_alloc(sizeof(fullscreen), 4);
  memcpy(SAB_G2H(fullscreen_va), fullscreen, sizeof(fullscreen));
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, fullscreen_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 0, 0, 255, 0, 0, 255, 2);
  check_pixel(rt, 63, 0, 255, 0, 0, 255, 2);
  check_pixel(rt, 0, 63, 255, 0, 0, 255, 2);
  check_pixel(rt, 63, 63, 255, 0, 0, 255, 2);

  /* Projected (XYZ) geometry orientation: identity transforms map NDC to the
   * top-left quadrant about the flipped viewport. */
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  struct xyz_color_vertex projected[3] = {
      {-1, 1, 0.25f, 0xFFFF0000u},
      {0, 1, 0.25f, 0xFFFF0000u},
      {-1, 0, 0.25f, 0xFFFF0000u}};
  draw_xyz_color(device, projected, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0, 255, 2);
  check_pixel(rt, 40, 8, 0, 0, 0, 255, 2);
  check_pixel(rt, 8, 40, 0, 0, 0, 255, 2);

  /* A real perspective projection and a world translation exercise the
   * row-vector matrix upload. */
  struct d3d_mat4 proj;
  memset(&proj, 0, sizeof(proj));
  proj.m[0] = 1.0f;  /* fov 90, aspect 1 */
  proj.m[5] = 1.0f;
  proj.m[10] = 100.0f / 99.0f;
  proj.m[11] = 1.0f;
  proj.m[14] = -100.0f / 99.0f;
  set_matrix(device, D3DTRANSFORMSTATE_PROJECTION, proj.m);
  struct xyz_color_vertex perspective[3] = {
      {-2, 2, 2, 0xFFFF0000u},
      {0, 2, 2, 0xFFFF0000u},
      {-2, 0, 2, 0xFFFF0000u}};
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_xyz_color(device, perspective, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0, 255, 2);
  check_pixel(rt, 40, 8, 0, 0, 0, 255, 2);
  struct d3d_mat4 identity_matrix;
  d3d_mat4_identity(&identity_matrix);
  set_matrix(device, D3DTRANSFORMSTATE_PROJECTION, identity_matrix.m);

  struct d3d_mat4 world;
  d3d_mat4_identity(&world);
  world.m[12] = 0.5f; /* row-major translation in the last row */
  set_matrix(device, D3DTRANSFORMSTATE_WORLD, world.m);
  struct xyz_color_vertex translated[3] = {
      {-1, 1, 0.25f, 0xFFFF0000u},
      {0, 1, 0.25f, 0xFFFF0000u},
      {-1, 0, 0.25f, 0xFFFF0000u}};
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_xyz_color(device, translated, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 32, 8, 255, 0, 0, 255, 2);
  check_pixel(rt, 8, 8, 0, 0, 0, 255, 2);
  set_matrix(device, D3DTRANSFORMSTATE_WORLD, identity_matrix.m);

  /* The view matrix uses the same row-vector upload. */
  struct d3d_mat4 view = identity_matrix;
  view.m[12] = 0.5f;
  set_matrix(device, D3DTRANSFORMSTATE_VIEW, view.m);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_xyz_color(device, translated, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 32, 8, 255, 0, 0, 255, 2);
  check_pixel(rt, 8, 8, 0, 0, 0, 255, 2);
  set_matrix(device, D3DTRANSFORMSTATE_VIEW, identity_matrix.m);

  /* Directional lighting: red light, white material, normal facing the
   * camera (D3D's camera looks down +z). */
  reset_common_state(device);
  set_state(device, D3DRS_LIGHTING, 1);
  const float white[4] = {1, 1, 1, 1};
  const float black[4] = {0, 0, 0, 1};
  set_material_rgba(device, white, black, black, black, 0.0f);
  const float to_scene[3] = {0, 0, 1};
  const float red[4] = {1, 0, 0, 1};
  set_directional_light(device, 0, to_scene, red, black);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  struct xyz_normal_vertex lit[3] = {
      {-1, 1, 0.25f, 0, 0, -1},
      {0, 1, 0.25f, 0, 0, -1},
      {-1, 0, 0.25f, 0, 0, -1}};
  draw_xyz_normal(device, lit, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 0, 0, 255, 2);

  /* Global ambient: white material ambient under a green ambient light
   * with all lights disabled. */
  SAB_CHECK(sab_test_com_call(device, D3DDEV_LIGHTENABLE, 2, 0, 0) == D3D_OK);
  set_state(device, D3DRS_AMBIENT, 0xFF00FF00u);
  set_material_rgba(device, white, white, black, black, 0.0f);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_xyz_normal(device, lit, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 0, 255, 0, 255, 3);
  set_state(device, D3DRS_AMBIENT, 0);
  reset_common_state(device);

  /* Specular lighting with a head-on normal and viewer: N = L = V, so the
   * half vector equals the normal and the material power exponent is 1. */
  set_state(device, D3DRS_LIGHTING, 1);
  set_state(device, D3DRS_SPECULARENABLE, 1);
  const float black_diffuse[4] = {0, 0, 0, 1};
  set_material_rgba(device, black_diffuse, black, white, black, 8.0f);
  set_directional_light(device, 0, to_scene, black, white);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_xyz_normal(device, lit, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 255, 255, 255, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_LIGHTENABLE, 2, 0, 0) == D3D_OK);
  reset_common_state(device);

  /* Linear table fog at depth 0.5 with a blue fog colour: half red, half
   * blue. */
  set_state(device, D3DRS_FOGENABLE, 1);
  set_state(device, D3DRS_FOGTABLEMODE, D3DFOG_LINEAR);
  set_state(device, D3DRS_FOGCOLOR, 0xFF0000FFu);
  set_state(device, D3DRS_FOGSTART, fbits(0.25f));
  set_state(device, D3DRS_FOGEND, fbits(0.75f));
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, quad_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 127, 0, 127, 255, 4);

  /* Vertex fog overrides table fog. */
  set_state(device, D3DRS_FOGTABLEMODE, D3DFOG_NONE);
  set_state(device, D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  struct xyz_color_vertex fogged[3] = {
      {-1, 1, 0.5f, 0xFFFF0000u},
      {0, 1, 0.5f, 0xFFFF0000u},
      {-1, 0, 0.5f, 0xFFFF0000u}};
  draw_xyz_color(device, fogged, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 127, 0, 127, 255, 4);
  reset_common_state(device);

  /* Two texture stages: red select, then add green. */
  struct sab_surface* tex_red = fake_surface_add(
      0x00700400u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  struct sab_surface* tex_green = fake_surface_add(
      0x00700401u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  SAB_CHECK(tex_red && tex_green);
  for (uint32_t y = 0; y < 8; ++y) {
    for (uint32_t x = 0; x < 8; ++x) {
      uint32_t vr = 0xFFFF0000u;
      uint32_t vg = 0xFF00FF00u;
      memcpy(tex_red->pixels + y * tex_red->pitch + x * 4, &vr, 4);
      memcpy(tex_green->pixels + y * tex_green->pitch + x * 4, &vg, 4);
    }
  }
  tex_red->sync = SAB_SYNC_CPU_NEWER;
  tex_green->sync = SAB_SYNC_CPU_NEWER;
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 0, 0x00700400u) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 1, 0x00700401u) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_COLOROP, D3DTOP_ADD) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_COLORARG2, D3DTA_CURRENT) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_ALPHAARG1, D3DTA_CURRENT) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 1,
                              D3DTSS_TEXCOORDINDEX, 0) == D3D_OK);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1,
                              tquad_va, 6, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 255, 255, 0, 255, 3);
  reset_common_state(device);

  /* Texture matrix: shift u by half the texture and wrap. */
  struct sab_surface* shifted = fake_surface_add(
      0x00700403u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  SAB_CHECK(shifted != NULL);
  for (uint32_t y = 0; y < 8; ++y) {
    for (uint32_t x = 0; x < 8; ++x) {
      uint32_t v = x < 4 ? 0xFFFF0000u : 0xFF0000FFu;
      memcpy(shifted->pixels + y * shifted->pitch + x * 4, &v, 4);
    }
  }
  shifted->sync = SAB_SYNC_CPU_NEWER;
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 0, 0x00700403u) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_TEXTURETRANSFORMFLAGS,
                              D3DTTFF_COUNT2) == D3D_OK);
  struct d3d_mat4 tex_shift;
  d3d_mat4_identity(&tex_shift);
  tex_shift.m[12] = 0.5f;
  set_matrix(device, D3DTRANSFORMSTATE_TEXTURE0, tex_shift.m);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1,
                              tquad_va, 6, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 4, 8, 0, 0, 255, 255, 3);
  check_pixel(rt, 12, 8, 255, 0, 0, 255, 3);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE) ==
            D3D_OK);
  struct d3d_mat4 tex_identity;
  d3d_mat4_identity(&tex_identity);
  set_matrix(device, D3DTRANSFORMSTATE_TEXTURE0, tex_identity.m);
  reset_common_state(device);

  /* Texture-factor source and alpha argument. */
  set_state(device, D3DRS_TEXTUREFACTOR, 0xFF00FF00u);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLORARG1, D3DTA_TFACTOR) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAARG1, D3DTA_TFACTOR) == D3D_OK);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, quad_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 0, 255, 0, 255, 3);
  reset_common_state(device);

  /* Colour-keyed texture: magenta texels are discarded. */
  struct sab_surface* keyed = fake_surface_add(
      0x00700402u, SAB_SURF_TEXTURE, SAB_FMT_ARGB8888, 8, 8);
  SAB_CHECK(keyed != NULL);
  for (uint32_t y = 0; y < 8; ++y) {
    for (uint32_t x = 0; x < 8; ++x) {
      uint32_t v = x < 4 ? 0xFFFF00FFu : 0xFFFFFFFFu;
      memcpy(keyed->pixels + y * keyed->pitch + x * 4, &v, 4);
    }
  }
  keyed->sync = SAB_SYNC_CPU_NEWER;
  keyed->has_color_key = true;
  keyed->color_key = 0xFFFF00FFu;
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURE, 2, 0, 0x00700402u) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLOROP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_COLORARG1, D3DTA_TEXTURE) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAOP, D3DTOP_SELECTARG1) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETTEXTURESTAGESTATE, 3, 0,
                              D3DTSS_ALPHAARG1, D3DTA_TEXTURE) == D3D_OK);
  set_state(device, D3DRS_COLORKEYENABLE, 1);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1,
                              tquad_va, 6, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 4, 8, 0, 0, 0, 255, 2);
  check_pixel(rt, 12, 8, 255, 255, 255, 255, 2);
  reset_common_state(device);

  /* Alpha blending: half-transparent red over black. */
  struct tl_vertex blend_quad[6];
  for (int i = 0; i < 6; ++i) {
    blend_quad[i] = quad[i];
    blend_quad[i].color = 0x80FF0000u;
  }
  uint32_t blend_va = sab_guest_alloc(sizeof(blend_quad), 4);
  memcpy(SAB_G2H(blend_va), blend_quad, sizeof(blend_quad));
  set_state(device, D3DRS_ALPHABLENDENABLE, 1);
  set_state(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
  set_state(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, blend_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 8, 127, 0, 0, 191, 5);
  set_state(device, D3DRS_ALPHABLENDENABLE, 0);

  /* Culling: D3D's clockwise front face maps to GL's clockwise window
   * orientation.  CULL_CCW keeps the clockwise triangle. */
  struct tl_vertex cw_tri[3] = {
      {0, 0, 0.5f, 1, 0xFFFF0000u},
      {16, 0, 0.5f, 1, 0xFFFF0000u},
      {0, 16, 0.5f, 1, 0xFFFF0000u}};
  struct tl_vertex ccw_tri[3] = {
      {0, 0, 0.5f, 1, 0xFF00FF00u},
      {0, 16, 0.5f, 1, 0xFF00FF00u},
      {16, 0, 0.5f, 1, 0xFF00FF00u}};
  uint32_t cw_va = sab_guest_alloc(sizeof(cw_tri), 4);
  uint32_t ccw_va = sab_guest_alloc(sizeof(ccw_tri), 4);
  memcpy(SAB_G2H(cw_va), cw_tri, sizeof(cw_tri));
  memcpy(SAB_G2H(ccw_va), ccw_tri, sizeof(ccw_tri));
  set_state(device, D3DRS_CULLMODE, D3DCULL_CCW);
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, cw_va, 3, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_DRAWPRIMITIVE, 5,
                              D3DPT_TRIANGLELIST,
                              D3DFVF_XYZRHW | D3DFVF_DIFFUSE, ccw_va, 3, 0) ==
            D3D_OK);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 4, 4, 255, 0, 0, 255, 2);
  set_state(device, D3DRS_CULLMODE, D3DCULL_NONE);

  /* A user clip plane in world space: keep x < 32. */
  float clip_plane[4] = {-1, 0, 0, 32};
  uint32_t plane_va = sab_guest_alloc(sizeof(clip_plane), 4);
  memcpy(SAB_G2H(plane_va), clip_plane, sizeof(clip_plane));
  SAB_CHECK(sab_test_com_call(device, D3DDEV_SETCLIPPLANE, 2, 0, plane_va) ==
            D3D_OK);
  set_state(device, D3DRS_CLIPPLANEENABLE, 1);
  struct tl_vertex wide_quad[6];
  for (int i = 0; i < 6; ++i) {
    wide_quad[i] = quad[i];
    wide_quad[i].x = (i == 1 || i == 3 || i == 4) ? 64.0f : 0.0f;
    wide_quad[i].y = (i == 2 || i == 4 || i == 5) ? 32.0f : 0.0f;
    wide_quad[i].color = 0xFFFF0000u;
  }
  uint32_t wide_va = sab_guest_alloc(sizeof(wide_quad), 4);
  memcpy(SAB_G2H(wide_va), wide_quad, sizeof(wide_quad));
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, wide_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 8, 16, 255, 0, 0, 255, 2);
  check_pixel(rt, 48, 16, 0, 0, 0, 255, 2);
  set_state(device, D3DRS_CLIPPLANEENABLE, 0);

  /* Viewport mapping for pre-transformed vertices. */
  set_viewport(device, 16, 16, 32, 32);
  struct tl_vertex full_quad[6];
  for (int i = 0; i < 6; ++i) {
    full_quad[i].x = (i == 1 || i == 3 || i == 4) ? 64.0f : 0.0f;
    full_quad[i].y = (i == 2 || i == 4 || i == 5) ? 64.0f : 0.0f;
    full_quad[i].z = 0.5f;
    full_quad[i].rhw = 1.0f;
    full_quad[i].color = 0xFF00FF00u;
  }
  uint32_t full_va = sab_guest_alloc(sizeof(full_quad), 4);
  memcpy(SAB_G2H(full_va), full_quad, sizeof(full_quad));
  clear_target(device, 0xFF000000u, 0, 0);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_BEGINSCENE, 0) == D3D_OK);
  draw_quad_tl(device, full_va, 6);
  SAB_CHECK(sab_test_com_call(device, D3DDEV_ENDSCENE, 0) == D3D_OK);
  sab_surface_download(rt);
  check_pixel(rt, 32, 32, 0, 255, 0, 255, 2);
  check_pixel(rt, 4, 4, 0, 0, 0, 255, 2);
  check_pixel(rt, 60, 60, 0, 0, 0, 255, 2);
  reset_common_state(device);

  fake_gfx_shutdown();
  return 0;
}
