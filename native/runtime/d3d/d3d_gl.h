/* OpenGL 3.3 backend for the Direct3D 7 device.
 *
 * ddraw owns the context and the surfaces; this file only makes the context
 * current, binds ddraw's render-target framebuffer, and issues draws.  All
 * GLSL generation and state translation lives in pure modules.
 */
#ifndef SAB_D3D_GL_H
#define SAB_D3D_GL_H

#include <stdbool.h>
#include <stdint.h>

#include "d3d_fvf.h"
#include "d3d_state.h"
#include "d3d_types.h"

struct d3d_vertex_stream {
  uint32_t fvf;
  struct d3d_fvf_layout layout;
  uint32_t vertex_count;
  uint32_t data_va; /* interleaved guest vertex array */
  const struct d3d_drawprimstrided_g* strided; /* guest pointers inside */
};

/* Draws one primitive.  `indices_va` is a guest VA of WORD indices, or 0. */
bool d3d_gl_draw(struct d3d_device_state* state, uint32_t primitive,
                 const struct d3d_vertex_stream* stream, uint32_t indices_va,
                 uint32_t index_count);

bool d3d_gl_clear(struct d3d_device_state* state, uint32_t flags,
                  uint32_t color, float z, uint32_t stencil,
                  uint32_t rect_count, const struct d3d_rect_g* rects);

/* IDirect3DDevice7::Load: copy (and convert) pixels between ddraw surfaces. */
bool d3d_gl_load(struct d3d_device_state* state, uint32_t dst_va,
                 int32_t dst_x, int32_t dst_y, uint32_t src_va,
                 const struct d3d_rect_g* src_rect);

/* Uploads a texture whose CPU copy is newer, without drawing. */
void d3d_gl_preload(uint32_t surface_va);

void d3d_gl_shutdown(void);

#endif /* SAB_D3D_GL_H */
