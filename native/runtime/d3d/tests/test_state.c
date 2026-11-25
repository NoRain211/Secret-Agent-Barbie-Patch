#include <string.h>

#include "d3d_state.h"
#include "sab/gfx.h"
#include "sab/testsupport.h"

static float float_bits(uint32_t bits) {
  float f;
  memcpy(&f, &bits, sizeof(f));
  return f;
}

static void test_defaults(void) {
  struct d3d_device_state s;
  d3d_device_state_init(&s, 640, 480);
  const uint32_t* rs = s.render_state;
  SAB_CHECK(rs[D3DRS_ZENABLE] == D3DZB_TRUE);
  SAB_CHECK(rs[D3DRS_FILLMODE] == D3DFILL_SOLID);
  SAB_CHECK(rs[D3DRS_SHADEMODE] == D3DSHADE_GOURAUD);
  SAB_CHECK(rs[D3DRS_ZWRITEENABLE] == 1);
  SAB_CHECK(rs[D3DRS_ALPHATESTENABLE] == 0);
  SAB_CHECK(rs[D3DRS_SRCBLEND] == D3DBLEND_ONE);
  SAB_CHECK(rs[D3DRS_DESTBLEND] == D3DBLEND_ZERO);
  SAB_CHECK(rs[D3DRS_CULLMODE] == D3DCULL_CCW);
  SAB_CHECK(rs[D3DRS_ZFUNC] == D3DCMP_LESSEQUAL);
  SAB_CHECK(rs[D3DRS_ALPHAREF] == 0);
  SAB_CHECK(rs[D3DRS_ALPHAFUNC] == D3DCMP_ALWAYS);
  SAB_CHECK(rs[D3DRS_DITHERENABLE] == 0);
  SAB_CHECK(rs[D3DRS_ALPHABLENDENABLE] == 0);
  SAB_CHECK(rs[D3DRS_FOGENABLE] == 0);
  SAB_CHECK(rs[D3DRS_SPECULARENABLE] == 0);
  SAB_CHECK(float_bits(rs[D3DRS_FOGSTART]) == 0.0f);
  SAB_CHECK(float_bits(rs[D3DRS_FOGEND]) == 1.0f);
  SAB_CHECK(float_bits(rs[D3DRS_FOGDENSITY]) == 1.0f);
  SAB_CHECK(rs[D3DRS_STENCILENABLE] == 0);
  SAB_CHECK(rs[D3DRS_STENCILFUNC] == D3DCMP_ALWAYS);
  SAB_CHECK(rs[D3DRS_STENCILFAIL] == D3DSTENCILOP_KEEP);
  SAB_CHECK(rs[D3DRS_STENCILMASK] == 0xFFFFFFFFu);
  SAB_CHECK(rs[D3DRS_TEXTUREFACTOR] == 0xFFFFFFFFu);
  SAB_CHECK(rs[D3DRS_CLIPPING] == 1);
  SAB_CHECK(rs[D3DRS_LIGHTING] == 1);
  SAB_CHECK(rs[D3DRS_COLORVERTEX] == 0);
  SAB_CHECK(rs[D3DRS_LOCALVIEWER] == 0);
  SAB_CHECK(rs[D3DRS_NORMALIZENORMALS] == 0);
  SAB_CHECK(rs[D3DRS_DIFFUSEMATERIALSOURCE] == D3DMCS_COLOR1);
  SAB_CHECK(rs[D3DRS_SPECULARMATERIALSOURCE] == D3DMCS_COLOR2);
  SAB_CHECK(rs[D3DRS_AMBIENTMATERIALSOURCE] == D3DMCS_MATERIAL);
  SAB_CHECK(rs[D3DRS_EMISSIVEMATERIALSOURCE] == D3DMCS_MATERIAL);
  SAB_CHECK(rs[D3DRS_VERTEXBLEND] == D3DVBF_DISABLE);

  SAB_CHECK(s.stage[0].state[D3DTSS_COLOROP] == D3DTOP_MODULATE);
  SAB_CHECK(s.stage[0].state[D3DTSS_COLORARG1] == D3DTA_TEXTURE);
  SAB_CHECK(s.stage[0].state[D3DTSS_COLORARG2] == D3DTA_CURRENT);
  SAB_CHECK(s.stage[0].state[D3DTSS_ALPHAOP] == D3DTOP_SELECTARG1);
  SAB_CHECK(s.stage[0].state[D3DTSS_ALPHAARG1] == D3DTA_TEXTURE);
  for (uint32_t i = 1; i < D3DMAX_TEXTURE_STAGES; ++i) {
    SAB_CHECK(s.stage[i].state[D3DTSS_COLOROP] == D3DTOP_DISABLE);
    SAB_CHECK(s.stage[i].state[D3DTSS_ALPHAOP] == D3DTOP_DISABLE);
    SAB_CHECK(s.stage[i].state[D3DTSS_TEXCOORDINDEX] == (uint32_t)i);
  }
  SAB_CHECK(s.stage[0].state[D3DTSS_MAGFILTER] == D3DTEXF_POINT);
  SAB_CHECK(s.stage[0].state[D3DTSS_MINFILTER] == D3DTEXF_POINT);
  SAB_CHECK(s.stage[0].state[D3DTSS_MIPFILTER] == D3DTEXF_NONE);
  SAB_CHECK(s.stage[0].state[D3DTSS_ADDRESSU] == D3DTADDRESS_WRAP);
  SAB_CHECK(s.stage[0].state[D3DTSS_ADDRESSV] == D3DTADDRESS_WRAP);

  SAB_CHECK(s.material.diffuse.r == 1.0f && s.material.diffuse.a == 1.0f);
  SAB_CHECK(s.material.specular.r == 0.0f);
  SAB_CHECK(s.material.power == 0.0f);
  for (uint32_t i = 0; i < D3DMAX_LIGHTS; ++i) SAB_CHECK(!s.light_enabled[i]);
  SAB_CHECK(s.light[0].type == D3DLIGHT_DIRECTIONAL);

  SAB_CHECK(s.viewport.width == 640 && s.viewport.height == 480);
  SAB_CHECK(s.viewport.min_z == 0.0f && s.viewport.max_z == 1.0f);
}

static void test_active_stages(void) {
  struct d3d_device_state s;
  d3d_device_state_init(&s, 640, 480);
  SAB_CHECK(d3d_active_stage_count(&s) == 1);
  s.stage[1].state[D3DTSS_COLOROP] = D3DTOP_ADD;
  SAB_CHECK(d3d_active_stage_count(&s) == 2);
  s.stage[2].state[D3DTSS_COLOROP] = D3DTOP_MODULATE;
  s.stage[3].state[D3DTSS_COLOROP] = D3DTOP_DISABLE;
  s.stage[4].state[D3DTSS_COLOROP] = D3DTOP_MODULATE;
  SAB_CHECK(d3d_active_stage_count(&s) == 3);
  s.stage[0].state[D3DTSS_COLOROP] = D3DTOP_DISABLE;
  SAB_CHECK(d3d_active_stage_count(&s) == 0);
}

static void test_translation(void) {
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_ZERO) == GL_ZERO);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_ONE) == GL_ONE);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_SRCCOLOR) == GL_SRC_COLOR);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_INVSRCCOLOR) == GL_ONE_MINUS_SRC_COLOR);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_SRCALPHA) == GL_SRC_ALPHA);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_INVSRCALPHA) ==
            GL_ONE_MINUS_SRC_ALPHA);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_DESTALPHA) == GL_DST_ALPHA);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_INVDESTALPHA) ==
            GL_ONE_MINUS_DST_ALPHA);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_DESTCOLOR) == GL_DST_COLOR);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_INVDESTCOLOR) ==
            GL_ONE_MINUS_DST_COLOR);
  SAB_CHECK(d3d_gl_blend_factor(D3DBLEND_SRCALPHASAT) == GL_SRC_ALPHA_SATURATE);

  SAB_CHECK(d3d_gl_compare(D3DCMP_NEVER) == GL_NEVER);
  SAB_CHECK(d3d_gl_compare(D3DCMP_LESS) == GL_LESS);
  SAB_CHECK(d3d_gl_compare(D3DCMP_EQUAL) == GL_EQUAL);
  SAB_CHECK(d3d_gl_compare(D3DCMP_LESSEQUAL) == GL_LEQUAL);
  SAB_CHECK(d3d_gl_compare(D3DCMP_GREATER) == GL_GREATER);
  SAB_CHECK(d3d_gl_compare(D3DCMP_NOTEQUAL) == GL_NOTEQUAL);
  SAB_CHECK(d3d_gl_compare(D3DCMP_GREATEREQUAL) == GL_GEQUAL);
  SAB_CHECK(d3d_gl_compare(D3DCMP_ALWAYS) == GL_ALWAYS);

  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_KEEP) == GL_KEEP);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_ZERO) == GL_ZERO);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_REPLACE) == GL_REPLACE);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_INCRSAT) == GL_INCR);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_DECRSAT) == GL_DECR);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_INVERT) == GL_INVERT);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_INCR) == GL_INCR_WRAP);
  SAB_CHECK(d3d_gl_stencil_op(D3DSTENCILOP_DECR) == GL_DECR_WRAP);

  SAB_CHECK(d3d_gl_address_mode(D3DTADDRESS_WRAP) == GL_REPEAT);
  SAB_CHECK(d3d_gl_address_mode(D3DTADDRESS_MIRROR) == GL_MIRRORED_REPEAT);
  SAB_CHECK(d3d_gl_address_mode(D3DTADDRESS_CLAMP) == GL_CLAMP_TO_EDGE);
  SAB_CHECK(d3d_gl_address_mode(D3DTADDRESS_BORDER) == GL_CLAMP_TO_BORDER);

  SAB_CHECK(d3d_gl_primitive(D3DPT_POINTLIST) == GL_POINTS);
  SAB_CHECK(d3d_gl_primitive(D3DPT_LINELIST) == GL_LINES);
  SAB_CHECK(d3d_gl_primitive(D3DPT_LINESTRIP) == GL_LINE_STRIP);
  SAB_CHECK(d3d_gl_primitive(D3DPT_TRIANGLELIST) == GL_TRIANGLES);
  SAB_CHECK(d3d_gl_primitive(D3DPT_TRIANGLESTRIP) == GL_TRIANGLE_STRIP);
  SAB_CHECK(d3d_gl_primitive(D3DPT_TRIANGLEFAN) == GL_TRIANGLE_FAN);

  SAB_CHECK(d3d_gl_mag_filter(D3DTEXF_POINT) == GL_NEAREST);
  SAB_CHECK(d3d_gl_mag_filter(D3DTEXF_LINEAR) == GL_LINEAR);
  SAB_CHECK(d3d_gl_min_filter(D3DTEXF_POINT, false) == GL_NEAREST);
  SAB_CHECK(d3d_gl_min_filter(D3DTEXF_LINEAR, false) == GL_LINEAR);
  SAB_CHECK(d3d_gl_min_filter(D3DTEXF_LINEAR, true) == GL_LINEAR_MIPMAP_LINEAR);

  SAB_CHECK(d3d_gl_fill_mode(D3DFILL_POINT) == GL_POINT);
  SAB_CHECK(d3d_gl_fill_mode(D3DFILL_WIREFRAME) == GL_LINE);
  SAB_CHECK(d3d_gl_fill_mode(D3DFILL_SOLID) == GL_FILL);

  SAB_CHECK(d3d_primitive_min_vertices(D3DPT_POINTLIST) == 1);
  SAB_CHECK(d3d_primitive_min_vertices(D3DPT_LINELIST) == 2);
  SAB_CHECK(d3d_primitive_min_vertices(D3DPT_TRIANGLELIST) == 3);
  SAB_CHECK(d3d_primitive_min_vertices(D3DPT_TRIANGLESTRIP) == 3);
  SAB_CHECK(d3d_primitive_min_vertices(D3DPT_TRIANGLEFAN) == 3);
  SAB_CHECK(d3d_primitive_min_vertices(99) == 0);
}

int main(void) {
  sab_test_init();
  test_defaults();
  test_active_stages();
  test_translation();
  return 0;
}
