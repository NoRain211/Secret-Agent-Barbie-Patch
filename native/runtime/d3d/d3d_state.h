/* Direct3D 7 device state and D3D→GL enum translation.
 *
 * The state model is a plain value structure so a state block is a memcpy
 * and tests can initialise/compare it without a GL context.  Translation
 * helpers return OpenGL enum values as integers; this header stays free of
 * GL headers so shader-generation tests do not need a context.
 */
#ifndef SAB_D3D_STATE_H
#define SAB_D3D_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "d3d_fvf.h"
#include "d3d_math.h"
#include "d3d_types.h"

struct d3d_texture_stage {
  uint32_t state[D3DTSS_MAX]; /* indexed by D3DTSS_* */
};

struct d3d_device_state {
  struct d3d_mat4 world[4]; /* WORLD, WORLD1..WORLD3 */
  struct d3d_mat4 view;
  struct d3d_mat4 projection;
  struct d3d_mat4 texture_matrix[D3DMAX_TEXTURE_STAGES];
  uint32_t render_state[D3DRS_MAX];
  struct d3d_texture_stage stage[D3DMAX_TEXTURE_STAGES];
  struct d3d_light7_g light[D3DMAX_LIGHTS];
  bool light_enabled[D3DMAX_LIGHTS];
  struct d3d_material7_g material;
  float ambient[4];
  struct d3d_viewport7_g viewport;
  float clip_plane[D3DMAXUSERCLIPPLANES][4];
  uint32_t target_width, target_height;
  uint32_t render_target_va;
  uint32_t original_render_target_va;
  uint32_t texture_va[D3DMAX_TEXTURE_STAGES];
  bool in_scene;
};

void d3d_device_state_init(struct d3d_device_state* s, uint32_t width,
                           uint32_t height);

/* GL enum translations (values match <GL/gl.h>). */
uint32_t d3d_gl_blend_factor(uint32_t d3d_blend);
uint32_t d3d_gl_compare(uint32_t d3d_cmp);
uint32_t d3d_gl_stencil_op(uint32_t d3d_op);
uint32_t d3d_gl_address_mode(uint32_t d3d_address);
uint32_t d3d_gl_primitive(uint32_t d3d_primitive);
uint32_t d3d_gl_mag_filter(uint32_t d3d_filter);
uint32_t d3d_gl_min_filter(uint32_t d3d_filter, bool mip_enabled);
uint32_t d3d_gl_fill_mode(uint32_t d3d_fill);

/* Number of vertices one D3D primitive consumes at minimum. */
uint32_t d3d_primitive_min_vertices(uint32_t d3d_primitive);

/* Highest stage index whose color op is enabled, plus one.  Stages after a
 * disabled stage are ignored by D3D and must not be generated. */
uint32_t d3d_active_stage_count(const struct d3d_device_state* s);

#endif /* SAB_D3D_STATE_H */
