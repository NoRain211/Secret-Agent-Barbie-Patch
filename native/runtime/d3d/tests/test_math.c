#include <math.h>
#include <string.h>

#include "d3d_math.h"
#include "sab/testsupport.h"

static int nearf(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static void test_matrices(void) {
  struct d3d_mat4 a, b, ab;
  memset(&a, 0, sizeof(a));
  memset(&b, 0, sizeof(b));
  /* Shear A: x' = x + 2y; scale B: diag(1,2,3,1). */
  a.m[0] = 1; a.m[1] = 2; a.m[5] = 1; a.m[10] = 1; a.m[15] = 1;
  b.m[0] = 1; b.m[5] = 2; b.m[10] = 3; b.m[15] = 1;
  d3d_mat4_multiply(&ab, &a, &b);
  SAB_CHECK(nearf(ab.m[0], 1, 1e-6f));
  SAB_CHECK(nearf(ab.m[1], 4, 1e-6f));
  SAB_CHECK(nearf(ab.m[5], 2, 1e-6f));
  SAB_CHECK(nearf(ab.m[10], 3, 1e-6f));

  struct d3d_mat4 inv, ident;
  SAB_CHECK(d3d_mat4_invert(&inv, &a));
  d3d_mat4_multiply(&ident, &a, &inv);
  for (int i = 0; i < 16; ++i) {
    SAB_CHECK(nearf(ident.m[i], i % 5 == 0 ? 1.0f : 0.0f, 1e-5f));
  }

  float v[4] = {1, 0, 0, 1};
  float out[4];
  d3d_mat4_transform(&a, v, out);
  SAB_CHECK(nearf(out[0], 1, 1e-6f));
  SAB_CHECK(nearf(out[1], 2, 1e-6f));
  SAB_CHECK(nearf(out[2], 0, 1e-6f));
  SAB_CHECK(nearf(out[3], 1, 1e-6f));

  float gl[16];
  d3d_mat4_transpose_gl(&a, gl);
  SAB_CHECK(nearf(gl[1], 0, 1e-6f)); /* A row 1 col 0 = 0 */
  SAB_CHECK(nearf(gl[4], 2, 1e-6f)); /* A row 0 col 1 = 2 */
}

static void test_normal_matrix(void) {
  /* Row-vector shear x' = x + y.  The inverse (GL normal matrix) maps the
   * +y normal to (-1, 1, 0). */
  struct d3d_mat4 m;
  d3d_mat4_identity(&m);
  m.m[1] = 1.0f;
  float n[9];
  d3d_mat4_normal_matrix_gl(&m, n);
  /* Column-major multiply by (0,1,0). */
  float x = n[3], y = n[4], z = n[5];
  SAB_CHECK(nearf(x, -1.0f, 1e-6f));
  SAB_CHECK(nearf(y, 1.0f, 1e-6f));
  SAB_CHECK(nearf(z, 0.0f, 1e-6f));
}

static void test_projection(void) {
  /* D3DXMatrixPerspectiveFovLH(pi/2, 4/3, 1, 100). */
  struct d3d_mat4 proj;
  memset(&proj, 0, sizeof(proj));
  const float fov = 1.57079632679f;
  const float aspect = 4.0f / 3.0f;
  const float zn = 1.0f, zf = 100.0f;
  const float h = 1.0f / tanf(fov * 0.5f);
  const float w = h / aspect;
  proj.m[0] = w;
  proj.m[5] = h;
  proj.m[10] = zf / (zf - zn);
  proj.m[11] = 1.0f;
  proj.m[14] = -zn * zf / (zf - zn);
  struct d3d_viewport7_g vp = {0, 0, 640, 480, 0.0f, 1.0f};
  float clip[4];

  const float near_center[3] = {0, 0, 1};
  d3d_project_xyz_clip(&proj, near_center, &vp, clip);
  SAB_CHECK(nearf(clip[0], 0, 1e-5f));
  SAB_CHECK(nearf(clip[1], 0, 1e-5f));
  SAB_CHECK(nearf(clip[2], -clip[3], 1e-5f)); /* GL near plane */

  const float far_center[3] = {0, 0, 100};
  d3d_project_xyz_clip(&proj, far_center, &vp, clip);
  SAB_CHECK(nearf(clip[2], clip[3], 1e-4f)); /* GL far plane */

  const float right_near[3] = {1, 0, 1};
  d3d_project_xyz_clip(&proj, right_near, &vp, clip);
  /* x_clip/w = 0.75 at the near plane. */
  SAB_CHECK(nearf(clip[0] / clip[3], 0.75f, 1e-5f));

  /* A non-default z range must move the GL depth. */
  vp.min_z = 0.25f;
  vp.max_z = 0.75f;
  d3d_project_xyz_clip(&proj, far_center, &vp, clip);
  SAB_CHECK(nearf(clip[2] / clip[3], 2.0f * 0.75f - 1.0f, 1e-4f));
}

static void test_pretransformed(void) {
  struct d3d_viewport7_g vp = {0, 0, 640, 480, 0.0f, 1.0f};
  float clip[4];
  float v[4] = {0.0f, 0.0f, 0.5f, 1.0f};
  d3d_pretransformed_clip(v, &vp, clip);
  SAB_CHECK(nearf(clip[0], -1.0f, 1e-6f)); /* top-left corner */
  SAB_CHECK(nearf(clip[1], 1.0f, 1e-6f));
  SAB_CHECK(nearf(clip[2], 0.0f, 1e-6f));
  SAB_CHECK(nearf(clip[3], 1.0f, 1e-6f));

  float c[4] = {320.0f, 240.0f, 0.0f, 1.0f};
  d3d_pretransformed_clip(c, &vp, clip);
  SAB_CHECK(nearf(clip[0], 0.0f, 1e-6f));
  SAB_CHECK(nearf(clip[1], 0.0f, 1e-6f));

  float edge[4] = {0.5f, 0.5f, 1.0f, 1.0f};
  d3d_pretransformed_clip(edge, &vp, clip);
  SAB_CHECK(nearf(clip[0], 2.0f * 0.5f / 640.0f - 1.0f, 1e-6f));
  SAB_CHECK(nearf(clip[1], 1.0f - 2.0f * 0.5f / 480.0f, 1e-6f));
  SAB_CHECK(nearf(clip[2], 1.0f, 1e-6f));

  vp.x = 100;
  vp.y = 50;
  vp.width = 200;
  vp.height = 100;
  float inside[4] = {200.0f, 100.0f, 0.5f, 1.0f};
  d3d_pretransformed_clip(inside, &vp, clip);
  SAB_CHECK(nearf(clip[0], 0.0f, 1e-6f));
  SAB_CHECK(nearf(clip[1], 0.0f, 1e-6f));
}

static void test_lighting(void) {
  SAB_CHECK(nearf(d3d_light_attenuation(0, 1, 0, 10, 2), 0.5f, 1e-6f));
  SAB_CHECK(nearf(d3d_light_attenuation(0, 1, 0, 10, 11), 0.0f, 1e-6f));
  SAB_CHECK(nearf(d3d_light_attenuation(1, 0, 0, 0, 100), 1.0f, 1e-6f));
  SAB_CHECK(nearf(d3d_light_attenuation(1, 1, 1, 0, 1), 1.0f / 3.0f, 1e-6f));

  const float theta = 1.57079632679f; /* 90 degrees: cos half = 0.7071 */
  const float phi = 3.14159265359f;   /* 180 degrees: cos half = 0 */
  SAB_CHECK(nearf(d3d_spot_factor(1.0f, theta, phi, 1.0f), 1.0f, 1e-5f));
  SAB_CHECK(nearf(d3d_spot_factor(0.70710678f, theta, phi, 1.0f), 1.0f, 1e-5f));
  SAB_CHECK(nearf(d3d_spot_factor(0.0f, theta, phi, 1.0f), 0.0f, 1e-5f));
  SAB_CHECK(nearf(d3d_spot_factor(0.5f, theta, phi, 1.0f),
                  0.5f / 0.70710678f, 1e-5f));
  SAB_CHECK(nearf(d3d_spot_factor(0.5f, theta, phi, 2.0f),
                  (0.5f / 0.70710678f) * (0.5f / 0.70710678f), 1e-5f));

  SAB_CHECK(nearf(d3d_fog_factor(D3DFOG_LINEAR, 10, 30, 1, 20), 0.5f, 1e-6f));
  SAB_CHECK(nearf(d3d_fog_factor(D3DFOG_LINEAR, 10, 30, 1, 5), 1.0f, 1e-6f));
  SAB_CHECK(nearf(d3d_fog_factor(D3DFOG_LINEAR, 10, 30, 1, 40), 0.0f, 1e-6f));
  SAB_CHECK(nearf(d3d_fog_factor(D3DFOG_EXP, 0, 1, 0.1f, 10),
                  expf(-1.0f), 1e-5f));
  SAB_CHECK(nearf(d3d_fog_factor(D3DFOG_EXP2, 0, 1, 0.1f, 10),
                  expf(-1.0f), 1e-5f));
  SAB_CHECK(nearf(d3d_fog_factor(D3DFOG_NONE, 0, 1, 1, 10), 1.0f, 1e-6f));

  float rgba[4];
  d3d_color_to_rgba(0x11223344u, rgba);
  SAB_CHECK(nearf(rgba[0], 0x22 / 255.0f, 1e-6f));
  SAB_CHECK(nearf(rgba[1], 0x33 / 255.0f, 1e-6f));
  SAB_CHECK(nearf(rgba[2], 0x44 / 255.0f, 1e-6f));
  SAB_CHECK(nearf(rgba[3], 0x11 / 255.0f, 1e-6f));
}

int main(void) {
  sab_test_init();
  test_matrices();
  test_normal_matrix();
  test_projection();
  test_pretransformed();
  test_lighting();
  return 0;
}
