/* Matrix, lighting and clip-space math for the Direct3D 7 device.
 *
 * All of this is pure: no OpenGL calls, so it can be unit tested without a
 * context.  Direct3D matrices are row-major and use row vectors
 * (v' = v * M); the vertex shader receives the transposed matrix and lets
 * GLSL's column-vector multiply do the same work.
 */
#ifndef SAB_D3D_MATH_H
#define SAB_D3D_MATH_H

#include <stdbool.h>
#include <stdint.h>

#include "d3d_types.h"

struct d3d_mat4 {
  float m[16]; /* row-major, m[row * 4 + col] */
};

void d3d_mat4_identity(struct d3d_mat4* out);
void d3d_mat4_copy(struct d3d_mat4* out, const struct d3d_mat4* in);
void d3d_mat4_multiply(struct d3d_mat4* out, const struct d3d_mat4* a,
                       const struct d3d_mat4* b);
/* out[4] = v * m (row vector). */
void d3d_mat4_transform(const struct d3d_mat4* m, const float v[4],
                        float out[4]);
/* Explicit transpose into a column-major array.  The GL backend does *not*
 * need this: it passes the row-major D3D array to glUniformMatrix4fv with
 * transpose=GL_FALSE, and GL's column-major interpretation performs exactly
 * the transpose that row-vector D3D math requires.  Kept for CPU tests. */
void d3d_mat4_transpose_gl(const struct d3d_mat4* m, float out[16]);
/* Inverse-transpose normal transform, as a column-major 3x3 for GLSL. */
void d3d_mat4_normal_matrix_gl(const struct d3d_mat4* m, float out[9]);
bool d3d_mat4_invert(struct d3d_mat4* out, const struct d3d_mat4* m);

/* D3D viewport transform for an already-projected clip position.
 *
 * The device renders into ddraw's GL texture with glViewport's Y origin
 * flipped, so GL texture row 0 is the D3D top row.  The returned values are
 * exactly what the vertex shader writes to gl_Position for XYZ vertices,
 * including the D3D z-range [0,1] to GL [-1,1] mapping.
 */
void d3d_project_xyz_clip(const struct d3d_mat4* world_view_proj,
                          const float position[3],
                          const struct d3d_viewport7_g* vp, float clip[4]);

/* Screen-space (XYZRHW) vertex to gl_Position.  D3D7 screen coordinates and
 * GL window coordinates are both corner-based; the rasterisers' different
 * sample-point conventions cancel, so a full-screen quad from (0,0) to
 * (width,height) covers every pixel (no extra half-pixel shift). */
void d3d_pretransformed_clip(const float position[4],
                             const struct d3d_viewport7_g* vp, float clip[4]);

/* D3D light attenuation: 1 / (a0 + a1*d + a2*d*d), zero outside range. */
float d3d_light_attenuation(float a0, float a1, float a2, float range,
                            float distance);
/* Angular spot falloff in [0,1]; theta is the umbra half-angle, phi the
 * penumbra half-angle (radians), falloff the exponent. */
float d3d_spot_factor(float cos_angle, float theta, float phi, float falloff);
float d3d_fog_factor(int mode, float start, float end, float density,
                     float distance);
/* Writes [r,g,b,a] in 0..1 from a D3DCOLOR (0xAARRGGBB). */
void d3d_color_to_rgba(uint32_t color, float out[4]);

#endif /* SAB_D3D_MATH_H */
