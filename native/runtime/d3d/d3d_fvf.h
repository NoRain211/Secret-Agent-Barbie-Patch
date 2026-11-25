/* Flexible Vertex Format decoding.
 *
 * D3D7 packs vertex components in a fixed order: position, vertex-blend
 * weights, normal, diffuse, specular, then up to eight texture coordinate
 * sets.  Each texture set is one to four floats selected by two FVF bits.
 */
#ifndef SAB_D3D_FVF_H
#define SAB_D3D_FVF_H

#include <stdbool.h>
#include <stdint.h>

#include "d3d_types.h"

enum d3d_position_kind {
  D3D_POSITION_NONE = 0,
  D3D_POSITION_XYZ,
  D3D_POSITION_XYZRHW,
  D3D_POSITION_XYZB,
};

struct d3d_fvf_layout {
  uint32_t fvf;
  uint32_t stride;
  enum d3d_position_kind position;
  uint8_t blend_weights; /* 1..5 for XYZB1..XYZB5 */
  bool has_normal;
  bool has_diffuse;
  bool has_specular;
  uint8_t tex_count;
  uint8_t tex_size[D3DMAX_TEXCOORDS];
  uint32_t position_offset;
  uint32_t blend_offset;
  uint32_t normal_offset;
  uint32_t diffuse_offset;
  uint32_t specular_offset;
  uint32_t tex_offset[D3DMAX_TEXCOORDS];
};

/* Returns false for formats the D3D7 HAL would reject. */
bool d3d_fvf_decode(uint32_t fvf, struct d3d_fvf_layout* out);

/* Space D3D reserves for one decoded vertex, in bytes. */
static inline uint32_t d3d_fvf_stride(const struct d3d_fvf_layout* l) {
  return l->stride;
}

#endif /* SAB_D3D_FVF_H */
