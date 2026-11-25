#include "d3d_fvf.h"

#include <string.h>

static uint8_t tex_size_from_bits(uint32_t bits) {
  switch (bits & 3u) {
    case 0: return 2;
    case 1: return 3;
    case 2: return 4;
    default: return 1;
  }
}

bool d3d_fvf_decode(uint32_t fvf, struct d3d_fvf_layout* out) {
  memset(out, 0, sizeof(*out));
  out->fvf = fvf;
  if (fvf & (D3DFVF_RESERVED0 | D3DFVF_RESERVED2)) return false;

  const uint32_t pos_mask = fvf & D3DFVF_POSITION_MASK;
  switch (pos_mask) {
    case D3DFVF_XYZ:
      out->position = D3D_POSITION_XYZ;
      break;
    case D3DFVF_XYZRHW:
      out->position = D3D_POSITION_XYZRHW;
      break;
    case D3DFVF_XYZB1:
    case D3DFVF_XYZB2:
    case D3DFVF_XYZB3:
    case D3DFVF_XYZB4:
    case D3DFVF_XYZB5:
      out->position = D3D_POSITION_XYZB;
      out->blend_weights = (uint8_t)(((pos_mask >> 1) & 7u) - 2u);
      break;
    default:
      return false;
  }

  out->has_normal = (fvf & D3DFVF_NORMAL) != 0;
  out->has_diffuse = (fvf & D3DFVF_DIFFUSE) != 0;
  out->has_specular = (fvf & D3DFVF_SPECULAR) != 0;
  out->tex_count = (uint8_t)((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
  if (out->tex_count > D3DMAX_TEXCOORDS) return false;

  /* XYZRHW is a transformed vertex and cannot carry normals or blend data. */
  if (out->position == D3D_POSITION_XYZRHW &&
      (out->has_normal || out->blend_weights != 0)) {
    return false;
  }

  uint32_t offset = 0;
  if (out->position == D3D_POSITION_XYZ || out->position == D3D_POSITION_XYZB) {
    out->position_offset = offset;
    offset += 3 * 4;
  } else {
    out->position_offset = offset; /* x, y, z, rhw */
    offset += 4 * 4;
  }
  if (out->blend_weights) {
    out->blend_offset = offset;
    offset += (uint32_t)out->blend_weights * 4u;
  }
  if (out->has_normal) {
    out->normal_offset = offset;
    offset += 3 * 4;
  }
  if (out->has_diffuse) {
    out->diffuse_offset = offset;
    offset += 4;
  }
  if (out->has_specular) {
    out->specular_offset = offset;
    offset += 4;
  }
  for (uint32_t i = 0; i < out->tex_count; ++i) {
    const uint32_t bits = (fvf >> (16u + i * 2u)) & 3u;
    out->tex_size[i] = tex_size_from_bits(bits);
    out->tex_offset[i] = offset;
    offset += (uint32_t)out->tex_size[i] * 4u;
  }
  out->stride = offset;
  return true;
}
