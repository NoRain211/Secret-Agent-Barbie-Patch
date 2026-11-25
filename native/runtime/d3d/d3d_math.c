#include "d3d_math.h"

#include <math.h>
#include <string.h>

void d3d_mat4_identity(struct d3d_mat4* out) {
  memset(out, 0, sizeof(*out));
  out->m[0] = out->m[5] = out->m[10] = out->m[15] = 1.0f;
}

void d3d_mat4_copy(struct d3d_mat4* out, const struct d3d_mat4* in) {
  memcpy(out->m, in->m, sizeof(out->m));
}

void d3d_mat4_multiply(struct d3d_mat4* out, const struct d3d_mat4* a,
                       const struct d3d_mat4* b) {
  struct d3d_mat4 r;
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      float sum = 0.0f;
      for (int k = 0; k < 4; ++k) {
        sum += a->m[row * 4 + k] * b->m[k * 4 + col];
      }
      r.m[row * 4 + col] = sum;
    }
  }
  *out = r;
}

void d3d_mat4_transform(const struct d3d_mat4* m, const float v[4],
                        float out[4]) {
  float r[4];
  for (int col = 0; col < 4; ++col) {
    r[col] = v[0] * m->m[0 * 4 + col] + v[1] * m->m[1 * 4 + col] +
             v[2] * m->m[2 * 4 + col] + v[3] * m->m[3 * 4 + col];
  }
  memcpy(out, r, sizeof(r));
}

void d3d_mat4_transpose_gl(const struct d3d_mat4* m, float out[16]) {
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      out[col * 4 + row] = m->m[row * 4 + col];
    }
  }
}

bool d3d_mat4_invert(struct d3d_mat4* out, const struct d3d_mat4* m) {
  const float* a = m->m;
  float inv[16];
  inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] -
           a[9] * a[6] * a[15] + a[9] * a[7] * a[14] +
           a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
  inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] +
           a[8] * a[6] * a[15] - a[8] * a[7] * a[14] -
           a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
  inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] -
           a[8] * a[5] * a[15] + a[8] * a[7] * a[13] +
           a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
  inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] +
            a[8] * a[5] * a[14] - a[8] * a[6] * a[13] -
            a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
  inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] +
           a[9] * a[2] * a[15] - a[9] * a[3] * a[14] -
           a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
  inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] -
           a[8] * a[2] * a[15] + a[8] * a[3] * a[14] +
           a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
  inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] +
           a[8] * a[1] * a[15] - a[8] * a[3] * a[13] -
           a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
  inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] -
            a[8] * a[1] * a[14] + a[8] * a[2] * a[13] +
            a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
  inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] -
           a[5] * a[2] * a[15] + a[5] * a[3] * a[14] +
           a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
  inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] +
           a[4] * a[2] * a[15] - a[4] * a[3] * a[14] -
           a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
  inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] -
            a[4] * a[1] * a[15] + a[4] * a[3] * a[13] +
            a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
  inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] +
            a[4] * a[1] * a[14] - a[4] * a[2] * a[13] -
            a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
  inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] +
           a[5] * a[2] * a[11] - a[5] * a[3] * a[10] -
           a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
  inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] -
           a[4] * a[2] * a[11] + a[4] * a[3] * a[10] +
           a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
  inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] +
            a[4] * a[1] * a[11] - a[4] * a[3] * a[9] -
            a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
  inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] -
            a[4] * a[1] * a[10] + a[4] * a[2] * a[9] +
            a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
  float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
  if (det == 0.0f) return false;
  det = 1.0f / det;
  for (int i = 0; i < 16; ++i) out->m[i] = inv[i] * det;
  return true;
}

void d3d_mat4_normal_matrix_gl(const struct d3d_mat4* m, float out[9]) {
  /* For row-vector D3D matrices the inverse-transpose is exactly what the
   * column-vector normal needs; glUniformMatrix3fv also wants it column
   * major, which is the transpose of the row-major inverse. */
  struct d3d_mat4 inv;
  if (!d3d_mat4_invert(&inv, m)) {
    out[0] = 1.0f; out[1] = 0.0f; out[2] = 0.0f;
    out[3] = 0.0f; out[4] = 1.0f; out[5] = 0.0f;
    out[6] = 0.0f; out[7] = 0.0f; out[8] = 1.0f;
    return;
  }
  /* GL mat3 is column-major: column 0 of the inverse comes first. */
  out[0] = inv.m[0];
  out[1] = inv.m[4];
  out[2] = inv.m[8];
  out[3] = inv.m[1];
  out[4] = inv.m[5];
  out[5] = inv.m[9];
  out[6] = inv.m[2];
  out[7] = inv.m[6];
  out[8] = inv.m[10];
}

void d3d_project_xyz_clip(const struct d3d_mat4* wvp, const float position[3],
                          const struct d3d_viewport7_g* vp, float clip[4]) {
  float p[4] = {position[0], position[1], position[2], 1.0f};
  float c[4];
  d3d_mat4_transform(wvp, p, c);
  /* D3D clip z is [0,w]; GL expects [-w,w].  The viewport's z range maps
   * D3D's normalised depth to the depth-buffer value. */
  const float zmin = vp ? vp->min_z : 0.0f;
  const float zmax = vp ? vp->max_z : 1.0f;
  clip[0] = c[0];
  clip[1] = c[1];
  clip[2] = c[2] * (2.0f * (zmax - zmin)) + c[3] * (2.0f * zmin - 1.0f);
  clip[3] = c[3];
}

void d3d_pretransformed_clip(const float position[4],
                             const struct d3d_viewport7_g* vp, float clip[4]) {
  const float w = (vp && vp->width) ? (float)vp->width : 1.0f;
  const float h = (vp && vp->height) ? (float)vp->height : 1.0f;
  const float vx = vp ? (float)vp->x : 0.0f;
  const float vy = vp ? (float)vp->y : 0.0f;
  /* Direct3D 7's pre-transformed coordinates are screen-space positions in
   * the same corner-based space GL uses for its window: a quad from (0,0) to
   * (w,h) covers exactly w*h pixels.  D3D's half-pixel rasterisation offset
   * is internal to the rasteriser, and GL's sample points at (i+0.5,j+0.5)
   * already compensate for it, so the vertex coordinates map 1:1.  Flipping
   * the GL viewport origin makes row 0 the top row. */
  clip[0] = 2.0f * (position[0] - vx) / w - 1.0f;
  clip[1] = 1.0f - 2.0f * (position[1] - vy) / h;
  clip[2] = 2.0f * position[2] - 1.0f;
  clip[3] = 1.0f;
}

float d3d_light_attenuation(float a0, float a1, float a2, float range,
                            float distance) {
  if (range > 0.0f && distance > range) return 0.0f;
  const float d = 1.0f / (a0 + a1 * distance + a2 * distance * distance);
  return d > 0.0f ? d : 0.0f;
}

float d3d_spot_factor(float cos_angle, float theta, float phi, float falloff) {
  const float inner = cosf(theta * 0.5f);
  const float outer = cosf(phi * 0.5f);
  const float denom = inner - outer;
  float t = 0.0f;
  if (fabsf(denom) > 1e-6f) t = (cos_angle - outer) / denom;
  else t = cos_angle >= inner ? 1.0f : 0.0f;
  if (t < 0.0f) t = 0.0f;
  if (t > 1.0f) t = 1.0f;
  const float e = falloff > 0.0f ? falloff : 1.0f;
  if (e != 1.0f) t = powf(t, e);
  return t;
}

float d3d_fog_factor(int mode, float start, float end, float density,
                     float distance) {
  float f;
  switch (mode) {
    case D3DFOG_EXP:
      f = expf(-density * distance);
      break;
    case D3DFOG_EXP2: {
      const float d = density * distance;
      f = expf(-d * d);
      break;
    }
    case D3DFOG_LINEAR: {
      const float span = end - start;
      f = span != 0.0f ? (end - distance) / span : (distance < end ? 1.0f : 0.0f);
      break;
    }
    default:
      return 1.0f;
  }
  if (f < 0.0f) f = 0.0f;
  if (f > 1.0f) f = 1.0f;
  return f;
}

void d3d_color_to_rgba(uint32_t color, float out[4]) {
  out[0] = (float)((color >> 16) & 0xFFu) / 255.0f;
  out[1] = (float)((color >> 8) & 0xFFu) / 255.0f;
  out[2] = (float)(color & 0xFFu) / 255.0f;
  out[3] = (float)((color >> 24) & 0xFFu) / 255.0f;
}
