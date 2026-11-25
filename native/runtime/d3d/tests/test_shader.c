#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d_fvf.h"
#include "d3d_shader.h"
#include "d3d_state.h"
#include "sab/gfx.h"
#include "sab/testsupport.h"
#include "tests/fake_gfx.h"

static void make_key(struct d3d_device_state* s, uint32_t fvf,
                     struct d3d_shader_key* key) {
  struct d3d_fvf_layout layout;
  SAB_CHECK(d3d_fvf_decode(fvf, &layout));
  d3d_shader_key_from_state(s, &layout, key);
}

static void check_source(const char* vs, const char* fs, const char* needle,
                         bool in_vertex) {
  SAB_CHECK(strstr(in_vertex ? vs : fs, needle) != NULL);
}

static GLuint compile_one(GLenum type, const char* src) {
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &src, NULL);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[8192];
    glGetShaderInfoLog(shader, (GLsizei)sizeof(log), NULL, log);
    sab_log("shader test: compilation failed: %s\n%s", log, src);
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

static void compile_pair(const char* vs, const char* fs) {
  GLuint v = compile_one(GL_VERTEX_SHADER, vs);
  SAB_CHECK(v != 0);
  GLuint f = compile_one(GL_FRAGMENT_SHADER, fs);
  SAB_CHECK(f != 0);
  GLuint p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  GLint ok = GL_FALSE;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetProgramInfoLog(p, (GLsizei)sizeof(log), NULL, log);
    sab_log("shader test: link failed: %s", log);
  }
  SAB_CHECK(ok == GL_TRUE);
  glDeleteProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
}

static void test_pure(void) {
  struct d3d_device_state s;
  d3d_device_state_init(&s, 640, 480);
  struct d3d_shader_key key;
  make_key(&s, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, &key);
  SAB_CHECK(key.lighting == 1);
  SAB_CHECK(key.position == D3D_POSITION_XYZ);
  char* vs = NULL;
  char* fs = NULL;
  SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
  check_source(vs, fs, "#version 330 core", true);
  check_source(vs, fs, "uniform mat4 u_proj;", true);
  free(vs);
  free(fs);

  struct d3d_shader_key key2 = key;
  key2.stage_count = 0;
  SAB_CHECK(d3d_shader_key_hash(&key) != d3d_shader_key_hash(&key2));

  /* Flat shading marks colour varyings flat. */
  s.render_state[D3DRS_SHADEMODE] = D3DSHADE_FLAT;
  make_key(&s, D3DFVF_XYZ | D3DFVF_DIFFUSE, &key);
  SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
  check_source(vs, fs, "flat out vec4 v_color;", true);
  check_source(vs, fs, "flat in vec4 v_color;", false);
  free(vs);
  free(fs);
  s.render_state[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD;

  /* Clip planes, texgen, table fog and vertex blending change the source. */
  s.render_state[D3DRS_CLIPPLANEENABLE] = 3;
  s.stage[0].state[D3DTSS_TEXCOORDINDEX] =
      D3DTSS_TCI_CAMERASPACENORMAL | 0;
  s.render_state[D3DRS_FOGENABLE] = 1;
  s.render_state[D3DRS_FOGTABLEMODE] = D3DFOG_EXP2;
  s.render_state[D3DRS_FOGVERTEXMODE] = D3DFOG_NONE;
  make_key(&s, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, &key);
  SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
  check_source(vs, fs, "gl_ClipDistance[0]", true);
  check_source(vs, fs, "gl_ClipDistance[1]", true);
  check_source(vs, fs, "tgen_n0", true);
  check_source(vs, fs, "gl_FragCoord.z", false);
  free(vs);
  free(fs);

  s.render_state[D3DRS_FOGTABLEMODE] = D3DFOG_NONE;
  s.render_state[D3DRS_FOGVERTEXMODE] = D3DFOG_LINEAR;
  s.render_state[D3DRS_RANGEFOGENABLE] = 1;
  s.render_state[D3DRS_VERTEXBLEND] = D3DVBF_2WEIGHTS;
  make_key(&s, D3DFVF_XYZB2 | D3DFVF_NORMAL, &key);
  SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
  check_source(vs, fs, "wremain", true);
  check_source(vs, fs, "v_fog", true);
  check_source(vs, fs, "length(cam)", true);
  free(vs);
  free(fs);
}

static void test_gl_compile_matrix(void) {
  struct d3d_device_state base;
  d3d_device_state_init(&base, 640, 480);

  const uint32_t fvfs[] = {
      D3DFVF_XYZ,
      D3DFVF_XYZ | D3DFVF_NORMAL,
      D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR,
      D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR |
          D3DFVF_TEX3,
      D3DFVF_XYZB5 | D3DFVF_NORMAL | D3DFVF_TEX1,
      D3DFVF_XYZRHW,
      D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2,
      D3DFVF_VERTEX,
      D3DFVF_LVERTEX,
      D3DFVF_TLVERTEX,
  };
  for (size_t i = 0; i < sizeof(fvfs) / sizeof(fvfs[0]); ++i) {
    struct d3d_shader_key key;
    struct d3d_device_state s = base;
    make_key(&s, fvfs[i], &key);
    char* vs = NULL;
    char* fs = NULL;
    SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
    compile_pair(vs, fs);
    free(vs);
    free(fs);
  }

  /* Every texture operation in both the colour and alpha slots. */
  for (uint32_t op = D3DTOP_DISABLE; op <= D3DTOP_DOTPRODUCT3; ++op) {
    struct d3d_device_state s = base;
    s.stage[0].state[D3DTSS_COLOROP] = op;
    s.stage[0].state[D3DTSS_ALPHAOP] = op;
    s.stage[0].state[D3DTSS_COLORARG1] = D3DTA_TEXTURE;
    s.stage[0].state[D3DTSS_COLORARG2] = D3DTA_CURRENT;
    s.texture_va[0] = 0x00600000u;
    struct d3d_shader_key key;
    make_key(&s, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1, &key);
    char* vs = NULL;
    char* fs = NULL;
    SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
    compile_pair(vs, fs);
    free(vs);
    free(fs);
  }

  /* All argument source combinations, including modifiers. */
  for (uint32_t arg = 0; arg < 64; ++arg) {
    struct d3d_device_state s = base;
    s.stage[0].state[D3DTSS_COLOROP] = D3DTOP_MODULATE;
    s.stage[0].state[D3DTSS_ALPHAOP] = D3DTOP_ADD;
    s.stage[0].state[D3DTSS_COLORARG1] = arg;
    s.stage[0].state[D3DTSS_COLORARG2] = (arg >> 1) | D3DTA_ALPHAREPLICATE;
    s.stage[0].state[D3DTSS_ALPHAARG1] = arg ^ D3DTA_COMPLEMENT;
    s.stage[0].state[D3DTSS_ALPHAARG2] = D3DTA_DIFFUSE;
    struct d3d_shader_key key;
    make_key(&s, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
             &key);
    char* vs = NULL;
    char* fs = NULL;
    SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
    compile_pair(vs, fs);
    free(vs);
    free(fs);
  }

  /* Alpha test functions, fog modes, clip planes, texture transforms. */
  for (uint32_t func = D3DCMP_NEVER; func <= D3DCMP_ALWAYS; ++func) {
    struct d3d_device_state s = base;
    s.render_state[D3DRS_ALPHATESTENABLE] = 1;
    s.render_state[D3DRS_ALPHAFUNC] = func;
    for (uint32_t fog = D3DFOG_EXP; fog <= D3DFOG_LINEAR; ++fog) {
      s.render_state[D3DRS_FOGENABLE] = 1;
      s.render_state[D3DRS_FOGTABLEMODE] = fog;
      s.render_state[D3DRS_FOGVERTEXMODE] = (fog == D3DFOG_EXP) ? D3DFOG_EXP2 : D3DFOG_NONE;
      struct d3d_shader_key key;
      make_key(&s, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1, &key);
      char* vs = NULL;
      char* fs = NULL;
      SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
      compile_pair(vs, fs);
      free(vs);
      free(fs);
    }
  }

  struct d3d_device_state s = base;
  s.render_state[D3DRS_CLIPPLANEENABLE] = 0x3F;
  for (uint32_t i = 0; i < 6; ++i) {
    s.clip_plane[i][0] = 0.0f;
    s.clip_plane[i][1] = 0.0f;
    s.clip_plane[i][2] = 0.0f;
    s.clip_plane[i][3] = 1.0f;
  }
  s.stage[0].state[D3DTSS_TEXCOORDINDEX] = D3DTSS_TCI_CAMERASPACEPOSITION;
  s.stage[0].state[D3DTSS_TEXTURETRANSFORMFLAGS] =
      D3DTTFF_COUNT3 | D3DTTFF_PROJECTED;
  s.stage[0].state[D3DTSS_COLOROP] = D3DTOP_BUMPENVMAPLUMINANCE;
  s.stage[0].state[D3DTSS_ALPHAOP] = D3DTOP_BLENDTEXTUREALPHAPM;
  struct d3d_shader_key key;
  make_key(&s, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, &key);
  char* vs = NULL;
  char* fs = NULL;
  SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
  compile_pair(vs, fs);
  free(vs);
  free(fs);

  /* Eight lights of every type. */
  s = base;
  for (uint32_t i = 0; i < D3DMAX_LIGHTS; ++i) {
    s.light_enabled[i] = true;
    s.light[i].type = (int)(D3DLIGHT_POINT + (i % 3));
    s.light[i].attenuation1 = 1.0f;
    s.light[i].range = 100.0f;
    s.light[i].theta = 0.5f;
    s.light[i].phi = 1.0f;
    s.light[i].falloff = 2.0f;
    s.light[i].diffuse.r = 1.0f;
  }
  s.render_state[D3DRS_SPECULARENABLE] = 1;
  s.render_state[D3DRS_LOCALVIEWER] = 1;
  make_key(&s, D3DFVF_XYZ | D3DFVF_NORMAL, &key);
  SAB_CHECK(d3d_shader_generate(&key, &vs, &fs));
  check_source(vs, fs, "acc_spec", true);
  compile_pair(vs, fs);
  free(vs);
  free(fs);
}

int main(void) {
  sab_test_init();
  test_pure();
  if (!fake_gfx_init()) {
    fprintf(stderr, "shader test: no GL 3.3 context, skipping GL compile\n");
    return 77;
  }
  test_gl_compile_matrix();
  fake_gfx_shutdown();
  return 0;
}
