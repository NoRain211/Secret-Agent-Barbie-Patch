#include "d3d_state.h"

#include <GL/gl.h>
#include <string.h>

static void mat_identity(struct d3d_mat4* m) {
  d3d_mat4_identity(m);
}

void d3d_device_state_init(struct d3d_device_state* s, uint32_t width,
                           uint32_t height) {
  memset(s, 0, sizeof(*s));
  for (int i = 0; i < 4; ++i) mat_identity(&s->world[i]);
  mat_identity(&s->view);
  mat_identity(&s->projection);
  for (int i = 0; i < (int)D3DMAX_TEXTURE_STAGES; ++i) {
    mat_identity(&s->texture_matrix[i]);
  }

  uint32_t* rs = s->render_state;
  rs[D3DRS_ZENABLE] = D3DZB_TRUE;
  rs[D3DRS_FILLMODE] = D3DFILL_SOLID;
  rs[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD;
  rs[D3DRS_LASTPIXEL] = 1;
  rs[D3DRS_ZWRITEENABLE] = 1;
  rs[D3DRS_ALPHATESTENABLE] = 0;
  rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
  rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
  rs[D3DRS_CULLMODE] = D3DCULL_CCW;
  rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
  rs[D3DRS_ALPHAREF] = 0;
  rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
  rs[D3DRS_DITHERENABLE] = 0;
  rs[D3DRS_ALPHABLENDENABLE] = 0;
  rs[D3DRS_FOGENABLE] = 0;
  rs[D3DRS_SPECULARENABLE] = 0;
  rs[D3DRS_FOGCOLOR] = 0;
  rs[D3DRS_FOGTABLEMODE] = D3DFOG_NONE;
  rs[D3DRS_FOGTABLESTART] = 0;
  rs[D3DRS_FOGTABLEEND] = 0x3F800000u;    /* 1.0f */
  rs[D3DRS_FOGTABLEDENSITY] = 0x3F800000u; /* 1.0f */
  rs[D3DRS_ZBIAS] = 0;
  rs[D3DRS_RANGEFOGENABLE] = 0;
  rs[D3DRS_STENCILENABLE] = 0;
  rs[D3DRS_STENCILFAIL] = D3DSTENCILOP_KEEP;
  rs[D3DRS_STENCILZFAIL] = D3DSTENCILOP_KEEP;
  rs[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
  rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
  rs[D3DRS_STENCILREF] = 0;
  rs[D3DRS_STENCILMASK] = 0xFFFFFFFFu;
  rs[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFFu;
  rs[D3DRS_TEXTUREFACTOR] = 0xFFFFFFFFu;
  for (int i = 0; i < (int)D3DMAX_TEXTURE_STAGES; ++i) rs[D3DRS_WRAP0 + i] = 0;
  rs[D3DRS_CLIPPING] = 1;
  rs[D3DRS_LIGHTING] = 1;
  rs[D3DRS_AMBIENT] = 0;
  rs[D3DRS_FOGVERTEXMODE] = D3DFOG_NONE;
  rs[D3DRS_COLORVERTEX] = 0;
  rs[D3DRS_LOCALVIEWER] = 0;
  rs[D3DRS_NORMALIZENORMALS] = 0;
  rs[D3DRS_COLORKEYBLENDENABLE] = 0;
  rs[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
  rs[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
  rs[D3DRS_AMBIENTMATERIALSOURCE] = D3DMCS_MATERIAL;
  rs[D3DRS_EMISSIVEMATERIALSOURCE] = D3DMCS_MATERIAL;
  rs[D3DRS_VERTEXBLEND] = D3DVBF_DISABLE;
  rs[D3DRS_CLIPPLANEENABLE] = 0;
  rs[D3DRS_COLORKEYENABLE] = 0;

  for (int i = 0; i < (int)D3DMAX_TEXTURE_STAGES; ++i) {
    struct d3d_texture_stage* st = &s->stage[i];
    st->state[D3DTSS_COLOROP] = i == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
    st->state[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
    st->state[D3DTSS_COLORARG2] = D3DTA_CURRENT;
    st->state[D3DTSS_ALPHAOP] = i == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
    st->state[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
    st->state[D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
    st->state[D3DTSS_BUMPENVMAT00] = 0x3F800000u; /* 1.0 */
    st->state[D3DTSS_BUMPENVMAT11] = 0x3F800000u; /* 1.0 */
    st->state[D3DTSS_TEXCOORDINDEX] = (uint32_t)i;
    st->state[D3DTSS_ADDRESS] = D3DTADDRESS_WRAP;
    st->state[D3DTSS_ADDRESSU] = D3DTADDRESS_WRAP;
    st->state[D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
    st->state[D3DTSS_BORDERCOLOR] = 0;
    st->state[D3DTSS_MAGFILTER] = D3DTEXF_POINT;
    st->state[D3DTSS_MINFILTER] = D3DTEXF_POINT;
    st->state[D3DTSS_MIPFILTER] = D3DTEXF_NONE;
    st->state[D3DTSS_MAXANISOTROPY] = 1;
    st->state[D3DTSS_BUMPENVLSCALE] = 0x3F800000u; /* 1.0 */
    st->state[D3DTSS_TEXTURETRANSFORMFLAGS] = D3DTTFF_DISABLE;
    s->texture_va[i] = 0;
  }

  s->material.diffuse.r = 1.0f;
  s->material.diffuse.g = 1.0f;
  s->material.diffuse.b = 1.0f;
  s->material.diffuse.a = 1.0f;
  s->material.ambient.a = 1.0f;
  s->material.specular.a = 1.0f;
  s->material.emissive.a = 1.0f;
  s->material.power = 0.0f;

  for (int i = 0; i < (int)D3DMAX_LIGHTS; ++i) {
    struct d3d_light7_g* l = &s->light[i];
    l->type = D3DLIGHT_DIRECTIONAL;
    l->direction.x = 0.0f;
    l->direction.y = 0.0f;
    l->direction.z = 1.0f;
    l->range = 0.0f;
    l->falloff = 0.0f;
    l->attenuation0 = 0.0f;
    l->attenuation1 = 1.0f;
    l->attenuation2 = 0.0f;
    l->theta = 0.0f;
    l->phi = 0.0f;
    s->light_enabled[i] = false;
  }

  s->viewport.x = 0;
  s->viewport.y = 0;
  s->viewport.width = width;
  s->viewport.height = height;
  s->viewport.min_z = 0.0f;
  s->viewport.max_z = 1.0f;
  s->target_width = width;
  s->target_height = height;
}

uint32_t d3d_gl_blend_factor(uint32_t b) {
  switch (b) {
    case D3DBLEND_ZERO: return GL_ZERO;
    case D3DBLEND_ONE: return GL_ONE;
    case D3DBLEND_SRCCOLOR: return GL_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return GL_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return GL_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return GL_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return GL_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return GL_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return GL_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE; /* D3DBLEND_BOTHSRCALPHA handled separately */
  }
}

uint32_t d3d_gl_compare(uint32_t c) {
  switch (c) {
    case D3DCMP_NEVER: return GL_NEVER;
    case D3DCMP_LESS: return GL_LESS;
    case D3DCMP_EQUAL: return GL_EQUAL;
    case D3DCMP_LESSEQUAL: return GL_LEQUAL;
    case D3DCMP_GREATER: return GL_GREATER;
    case D3DCMP_NOTEQUAL: return GL_NOTEQUAL;
    case D3DCMP_GREATEREQUAL: return GL_GEQUAL;
    default: return GL_ALWAYS;
  }
}

uint32_t d3d_gl_stencil_op(uint32_t op) {
  switch (op) {
    case D3DSTENCILOP_KEEP: return GL_KEEP;
    case D3DSTENCILOP_ZERO: return GL_ZERO;
    case D3DSTENCILOP_REPLACE: return GL_REPLACE;
    case D3DSTENCILOP_INCRSAT: return GL_INCR;
    case D3DSTENCILOP_DECRSAT: return GL_DECR;
    case D3DSTENCILOP_INVERT: return GL_INVERT;
    case D3DSTENCILOP_INCR: return GL_INCR_WRAP;
    case D3DSTENCILOP_DECR: return GL_DECR_WRAP;
    default: return GL_KEEP;
  }
}

uint32_t d3d_gl_address_mode(uint32_t a) {
  switch (a) {
    case D3DTADDRESS_MIRROR: return GL_MIRRORED_REPEAT;
    case D3DTADDRESS_CLAMP: return GL_CLAMP_TO_EDGE;
    case D3DTADDRESS_BORDER: return GL_CLAMP_TO_BORDER;
    default: return GL_REPEAT;
  }
}

uint32_t d3d_gl_primitive(uint32_t p) {
  switch (p) {
    case D3DPT_POINTLIST: return GL_POINTS;
    case D3DPT_LINELIST: return GL_LINES;
    case D3DPT_LINESTRIP: return GL_LINE_STRIP;
    case D3DPT_TRIANGLELIST: return GL_TRIANGLES;
    case D3DPT_TRIANGLESTRIP: return GL_TRIANGLE_STRIP;
    case D3DPT_TRIANGLEFAN: return GL_TRIANGLE_FAN;
    default: return 0;
  }
}

uint32_t d3d_gl_mag_filter(uint32_t f) {
  return f == D3DTEXF_LINEAR || f == D3DTEXF_ANISOTROPIC ? GL_LINEAR
                                                          : GL_NEAREST;
}

uint32_t d3d_gl_min_filter(uint32_t f, bool mip_enabled) {
  const bool linear = f == D3DTEXF_LINEAR || f == D3DTEXF_ANISOTROPIC;
  if (mip_enabled) return linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST;
  return linear ? GL_LINEAR : GL_NEAREST;
}

uint32_t d3d_gl_fill_mode(uint32_t f) {
  switch (f) {
    case D3DFILL_POINT: return GL_POINT;
    case D3DFILL_WIREFRAME: return GL_LINE;
    default: return GL_FILL;
  }
}

uint32_t d3d_primitive_min_vertices(uint32_t p) {
  switch (p) {
    case D3DPT_POINTLIST: return 1;
    case D3DPT_LINELIST: return 2;
    case D3DPT_LINESTRIP: return 2;
    case D3DPT_TRIANGLELIST: return 3;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return 3;
    default: return 0;
  }
}

uint32_t d3d_active_stage_count(const struct d3d_device_state* s) {
  uint32_t count = 0;
  for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i) {
    if (s->stage[i].state[D3DTSS_COLOROP] == D3DTOP_DISABLE) break;
    count = i + 1;
  }
  return count;
}
