#include "d3d_gl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d_shader.h"
#include "sab/guest.h"
#include "sab/gfx.h"

#define D3D_MAX_PROGRAMS 64

struct program_entry {
  bool used;
  uint64_t hash;
  struct d3d_shader_key key;
  GLuint program;
  GLint u_proj;
  GLint u_world;
  GLint u_view;
  GLint u_normal_cam;
  GLint u_viewport;
  GLint u_zrange;
  GLint u_texmat[D3DMAX_TEXTURE_STAGES];
  GLint u_light_pos;
  GLint u_light_dir;
  GLint u_light_diffuse;
  GLint u_light_specular;
  GLint u_light_ambient;
  GLint u_light_atten;
  GLint u_light_spot;
  GLint u_mat_diffuse;
  GLint u_mat_ambient;
  GLint u_mat_specular;
  GLint u_mat_emissive;
  GLint u_mat_power;
  GLint u_global_ambient;
  GLint u_fog_start;
  GLint u_fog_end;
  GLint u_fog_density;
  GLint u_fog_color;
  GLint u_alpha_ref;
  GLint u_tfactor;
  GLint u_clip_plane;
  GLint u_tex[D3DMAX_TEXTURE_STAGES];
  GLint u_color_key;
  GLint u_key_color;
  GLint u_key_epsilon;
};

static struct program_entry g_programs[D3D_MAX_PROGRAMS];
static GLuint g_vao;
static GLuint g_vbo;
static GLuint g_ibo;
static GLuint g_white_texture;
static struct gpu_vertex* g_vertices;
static size_t g_vertex_capacity;
static bool g_has_aniso;
static bool g_checked_aniso;

struct gpu_vertex {
  float position[3];
  float normal[3];
  uint8_t diffuse[4];
  uint8_t specular[4];
  float texcoord[D3DMAX_TEXCOORDS][4];
  float weights[4];
  float weight4;
};
_Static_assert(offsetof(struct gpu_vertex, normal) == 12, "vertex layout");
_Static_assert(offsetof(struct gpu_vertex, diffuse) == 24, "vertex layout");
_Static_assert(offsetof(struct gpu_vertex, specular) == 28, "vertex layout");
_Static_assert(offsetof(struct gpu_vertex, texcoord) == 32, "vertex layout");
_Static_assert(offsetof(struct gpu_vertex, weights) == 160, "vertex layout");
_Static_assert(sizeof(struct gpu_vertex) == 180, "vertex layout");

static float read_float(uint32_t va) {
  uint32_t bits = sab_rd32(va);
  float f;
  memcpy(&f, &bits, sizeof(f));
  return f;
}

static void read_color(uint32_t va, uint8_t out[4]) {
  uint32_t c = sab_rd32(va);
  out[0] = (uint8_t)(c & 0xFFu);
  out[1] = (uint8_t)((c >> 8) & 0xFFu);
  out[2] = (uint8_t)((c >> 16) & 0xFFu);
  out[3] = (uint8_t)((c >> 24) & 0xFFu);
}

static void surface_color_rgba(const struct sab_surface* s, uint32_t color,
                               float out[4]) {
  float r = 0, g = 0, b = 0, a = 1.0f;
  switch (s ? s->format : SAB_FMT_ARGB8888) {
    case SAB_FMT_RGB565:
      r = (float)((color >> 11) & 0x1Fu) / 31.0f;
      g = (float)((color >> 5) & 0x3Fu) / 63.0f;
      b = (float)(color & 0x1Fu) / 31.0f;
      break;
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
      r = (float)((color >> 10) & 0x1Fu) / 31.0f;
      g = (float)((color >> 5) & 0x1Fu) / 31.0f;
      b = (float)(color & 0x1Fu) / 31.0f;
      a = (s->format == SAB_FMT_ARGB1555 && (color & 0x8000u)) ? 1.0f : 0.0f;
      if (s->format == SAB_FMT_XRGB1555) a = 1.0f;
      break;
    case SAB_FMT_ARGB4444:
      r = (float)((color >> 8) & 0xFu) / 15.0f;
      g = (float)((color >> 4) & 0xFu) / 15.0f;
      b = (float)(color & 0xFu) / 15.0f;
      a = (float)((color >> 12) & 0xFu) / 15.0f;
      break;
    case SAB_FMT_PAL8:
      r = g = b = (float)(color & 0xFFu) / 255.0f;
      break;
    default:
      b = (float)(color & 0xFFu) / 255.0f;
      g = (float)((color >> 8) & 0xFFu) / 255.0f;
      r = (float)((color >> 16) & 0xFFu) / 255.0f;
      a = (float)((color >> 24) & 0xFFu) / 255.0f;
      break;
  }
  out[0] = r;
  out[1] = g;
  out[2] = b;
  out[3] = a;
}

static GLuint compile_shader(GLenum type, const char* src, const char* label) {
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &src, NULL);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096];
    log[0] = '\0';
    glGetShaderInfoLog(shader, (GLsizei)sizeof(log), NULL, log);
    sab_log("d3d: %s shader compilation failed: %s", label, log);
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

static void cache_uniforms(struct program_entry* e) {
  GLuint p = e->program;
  e->u_proj = glGetUniformLocation(p, D3D_SHADER_U_PROJ);
  e->u_world = glGetUniformLocation(p, D3D_SHADER_U_WORLD "[0]");
  e->u_view = glGetUniformLocation(p, D3D_SHADER_U_VIEW);
  e->u_normal_cam = glGetUniformLocation(p, D3D_SHADER_U_NORMAL_CAM);
  e->u_viewport = glGetUniformLocation(p, D3D_SHADER_U_VIEWPORT);
  e->u_zrange = glGetUniformLocation(p, D3D_SHADER_U_ZRANGE);
  char name[64];
  for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i) {
    snprintf(name, sizeof(name), "%s%d", D3D_SHADER_U_TEXMAT, i);
    e->u_texmat[i] = glGetUniformLocation(p, name);
    snprintf(name, sizeof(name), "%s%d", D3D_SHADER_U_TEX_PREFIX, i);
    e->u_tex[i] = glGetUniformLocation(p, name);
  }
  e->u_light_pos = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_POS "[0]");
  e->u_light_dir = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_DIR "[0]");
  e->u_light_diffuse = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_DIFFUSE "[0]");
  e->u_light_specular = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_SPECULAR "[0]");
  e->u_light_ambient = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_AMBIENT "[0]");
  e->u_light_atten = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_ATTEN "[0]");
  e->u_light_spot = glGetUniformLocation(p, D3D_SHADER_U_LIGHT_SPOT "[0]");
  e->u_mat_diffuse = glGetUniformLocation(p, D3D_SHADER_U_MAT_DIFFUSE);
  e->u_mat_ambient = glGetUniformLocation(p, D3D_SHADER_U_MAT_AMBIENT);
  e->u_mat_specular = glGetUniformLocation(p, D3D_SHADER_U_MAT_SPECULAR);
  e->u_mat_emissive = glGetUniformLocation(p, D3D_SHADER_U_MAT_EMISSIVE);
  e->u_mat_power = glGetUniformLocation(p, D3D_SHADER_U_MAT_POWER);
  e->u_global_ambient = glGetUniformLocation(p, D3D_SHADER_U_GLOBAL_AMBIENT);
  e->u_fog_start = glGetUniformLocation(p, D3D_SHADER_U_FOG_START);
  e->u_fog_end = glGetUniformLocation(p, D3D_SHADER_U_FOG_END);
  e->u_fog_density = glGetUniformLocation(p, D3D_SHADER_U_FOG_DENSITY);
  e->u_fog_color = glGetUniformLocation(p, D3D_SHADER_U_FOG_COLOR);
  e->u_alpha_ref = glGetUniformLocation(p, D3D_SHADER_U_ALPHA_REF);
  e->u_tfactor = glGetUniformLocation(p, D3D_SHADER_U_TFACTOR);
  e->u_clip_plane = glGetUniformLocation(p, D3D_SHADER_U_CLIP_PLANE "[0]");
  e->u_color_key = glGetUniformLocation(p, D3D_SHADER_U_COLOR_KEY);
  e->u_key_color = glGetUniformLocation(p, D3D_SHADER_U_KEY_COLOR);
  e->u_key_epsilon = glGetUniformLocation(p, D3D_SHADER_U_KEY_EPSILON);
}

static void destroy_programs(void) {
  for (int i = 0; i < D3D_MAX_PROGRAMS; ++i) {
    if (g_programs[i].program) glDeleteProgram(g_programs[i].program);
    memset(&g_programs[i], 0, sizeof(g_programs[i]));
  }
}

static struct program_entry* get_program(const struct d3d_shader_key* key,
                                         uint64_t hash) {
  for (int i = 0; i < D3D_MAX_PROGRAMS; ++i) {
    struct program_entry* e = &g_programs[i];
    if (e->used && e->hash == hash && memcmp(&e->key, key, sizeof(*key)) == 0) {
      return e;
    }
  }
  int slot = -1;
  for (int i = 0; i < D3D_MAX_PROGRAMS; ++i) {
    if (!g_programs[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    /* Old D3D7 titles use a handful of state combinations; if a pathological
     * one exceeds the cache, start over rather than thrash the cache. */
    destroy_programs();
    slot = 0;
  }

  char* vs_src = NULL;
  char* fs_src = NULL;
  if (!d3d_shader_generate(key, &vs_src, &fs_src)) return NULL;
  GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src, "vertex");
  GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src, "fragment");
  free(vs_src);
  free(fs_src);
  if (!vs || !fs) {
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    return NULL;
  }
  GLuint program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    log[0] = '\0';
    glGetProgramInfoLog(program, (GLsizei)sizeof(log), NULL, log);
    sab_log("d3d: program link failed: %s", log);
    glDeleteProgram(program);
    return NULL;
  }

  struct program_entry* e = &g_programs[slot];
  memset(e, 0, sizeof(*e));
  e->used = true;
  e->hash = hash;
  e->key = *key;
  e->program = program;
  cache_uniforms(e);
  return e;
}

static bool ensure_objects(void) {
  if (!g_vao) {
    glGenVertexArrays(1, &g_vao);
    glGenBuffers(1, &g_vbo);
    glGenBuffers(1, &g_ibo);
    if (!g_vao || !g_vbo || !g_ibo) return false;
  }
  if (!g_white_texture) {
    glGenTextures(1, &g_white_texture);
    glBindTexture(GL_TEXTURE_2D, g_white_texture);
    const uint8_t white[4] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  return true;
}

static void detect_anisotropy(void) {
  if (g_checked_aniso) return;
  g_checked_aniso = true;
  GLint count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &count);
  for (GLint i = 0; i < count; ++i) {
    const GLubyte* ext = glGetStringi(GL_EXTENSIONS, (GLuint)i);
    if (ext && strstr((const char*)ext, "GL_EXT_texture_filter_anisotropic")) {
      g_has_aniso = true;
      break;
    }
  }
}

static struct sab_surface* surface_for(uint32_t va) {
  return va ? sab_surface_from_guest(va) : NULL;
}

static bool fill_vertex(struct gpu_vertex* out, const struct d3d_vertex_stream* stream,
                        uint32_t index) {
  const struct d3d_fvf_layout* l = &stream->layout;
  memset(out, 0, sizeof(*out));
  out->normal[2] = 1.0f;
  out->diffuse[0] = out->diffuse[1] = out->diffuse[2] = 0xFF;
  out->diffuse[3] = 0xFF;
  for (uint32_t i = 0; i < D3DMAX_TEXCOORDS; ++i) out->texcoord[i][3] = 1.0f;

  uint32_t vertex_va = 0;
  if (!stream->strided) {
    vertex_va = stream->data_va + index * l->stride;
  }

  uint32_t pos_addr = 0;
  if (stream->strided) {
    if (stream->strided->position.data)
      pos_addr = stream->strided->position.data +
                 index * stream->strided->position.stride;
  } else {
    pos_addr = vertex_va + l->position_offset;
  }
  if (!pos_addr) return false;
  out->position[0] = read_float(pos_addr);
  out->position[1] = read_float(pos_addr + 4);
  out->position[2] = read_float(pos_addr + 8);

  if (l->blend_weights) {
    if (stream->strided) {
      /* D3D7's strided draws carry no blend-weight pointers; use weight 1
       * on world matrix 0. */
      out->weights[0] = 1.0f;
    } else {
      const uint32_t base = vertex_va + l->blend_offset;
      const uint32_t n = l->blend_weights > 5 ? 5 : l->blend_weights;
      for (uint32_t i = 0; i < n; ++i) out->weights[i] = read_float(base + i * 4);
    }
  }

  if (l->has_normal) {
    uint32_t addr = 0;
    if (stream->strided) {
      if (stream->strided->normal.data)
        addr = stream->strided->normal.data +
               index * stream->strided->normal.stride;
    } else {
      addr = vertex_va + l->normal_offset;
    }
    if (addr) {
      out->normal[0] = read_float(addr);
      out->normal[1] = read_float(addr + 4);
      out->normal[2] = read_float(addr + 8);
    }
  }
  if (l->has_diffuse) {
    uint32_t addr = 0;
    if (stream->strided) {
      if (stream->strided->diffuse.data)
        addr = stream->strided->diffuse.data +
               index * stream->strided->diffuse.stride;
    } else {
      addr = vertex_va + l->diffuse_offset;
    }
    if (addr) read_color(addr, out->diffuse);
  }
  if (l->has_specular) {
    uint32_t addr = 0;
    if (stream->strided) {
      if (stream->strided->specular.data)
        addr = stream->strided->specular.data +
               index * stream->strided->specular.stride;
    } else {
      addr = vertex_va + l->specular_offset;
    }
    if (addr) read_color(addr, out->specular);
  }
  for (uint32_t t = 0; t < l->tex_count; ++t) {
    uint32_t addr = 0;
    if (stream->strided) {
      if (stream->strided->texcoord[t].data)
        addr = stream->strided->texcoord[t].data +
               index * stream->strided->texcoord[t].stride;
    } else {
      addr = vertex_va + l->tex_offset[t];
    }
    if (!addr) continue;
    const uint32_t n = l->tex_size[t] > 4 ? 4 : l->tex_size[t];
    for (uint32_t c = 0; c < n; ++c) out->texcoord[t][c] = read_float(addr + c * 4);
  }
  return true;
}

static struct gpu_vertex* ensure_vertex_capacity(size_t count) {
  if (count <= g_vertex_capacity) return g_vertices;
  size_t cap = g_vertex_capacity ? g_vertex_capacity : 256;
  while (cap < count) cap *= 2;
  struct gpu_vertex* p =
      (struct gpu_vertex*)realloc(g_vertices, cap * sizeof(*p));
  if (!p) return NULL;
  g_vertices = p;
  g_vertex_capacity = cap;
  return p;
}

static void set_tex_stream_parameters(const struct d3d_device_state* state,
                                      uint32_t stage) {
  const uint32_t* t = state->stage[stage].state;
  uint32_t address_u = t[D3DTSS_ADDRESSU] ? t[D3DTSS_ADDRESSU] : t[D3DTSS_ADDRESS];
  uint32_t address_v = t[D3DTSS_ADDRESSV] ? t[D3DTSS_ADDRESSV] : t[D3DTSS_ADDRESS];
  const uint32_t wrap = state->render_state[D3DRS_WRAP0 + stage];
  if (wrap & 1u) address_u = D3DTADDRESS_WRAP;
  if (wrap & 2u) address_v = D3DTADDRESS_WRAP;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                  (GLint)d3d_gl_address_mode(address_u));
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,
                  (GLint)d3d_gl_address_mode(address_v));
  const GLuint mag = d3d_gl_mag_filter(t[D3DTSS_MAGFILTER]);
  const GLuint min = d3d_gl_min_filter(t[D3DTSS_MINFILTER], false);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)mag);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)min);
  float border[4];
  d3d_color_to_rgba(t[D3DTSS_BORDERCOLOR], border);
  glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
  if (t[D3DTSS_MAXANISOTROPY] > 1 &&
      t[D3DTSS_MAGFILTER] == D3DTEXF_ANISOTROPIC) {
    detect_anisotropy();
    if (g_has_aniso) {
      GLfloat value = (GLfloat)t[D3DTSS_MAXANISOTROPY];
      if (value > 16.0f) value = 16.0f;
      glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, value);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
  }
}

static void apply_render_state(const struct d3d_device_state* state,
                               struct sab_surface* rt) {
  const uint32_t* rs = state->render_state;

  if (rs[D3DRS_ZENABLE]) {
    glEnable(GL_DEPTH_TEST);
  } else {
    glDisable(GL_DEPTH_TEST);
  }
  glDepthMask(rs[D3DRS_ZWRITEENABLE] ? GL_TRUE : GL_FALSE);
  glDepthFunc((GLenum)d3d_gl_compare(rs[D3DRS_ZFUNC]));
  glDepthRange(0.0, 1.0);

  if (rs[D3DRS_STENCILENABLE]) {
    glEnable(GL_STENCIL_TEST);
    glStencilFunc((GLenum)d3d_gl_compare(rs[D3DRS_STENCILFUNC]),
                  (GLint)rs[D3DRS_STENCILREF], (GLuint)rs[D3DRS_STENCILMASK]);
    glStencilMask((GLuint)rs[D3DRS_STENCILWRITEMASK]);
    glStencilOp((GLenum)d3d_gl_stencil_op(rs[D3DRS_STENCILFAIL]),
                (GLenum)d3d_gl_stencil_op(rs[D3DRS_STENCILZFAIL]),
                (GLenum)d3d_gl_stencil_op(rs[D3DRS_STENCILPASS]));
  } else {
    glDisable(GL_STENCIL_TEST);
  }

  if (rs[D3DRS_ALPHABLENDENABLE]) {
    glEnable(GL_BLEND);
    const uint32_t src = rs[D3DRS_SRCBLEND];
    const uint32_t dst = rs[D3DRS_DESTBLEND];
    if (src == D3DBLEND_BOTHSRCALPHA) {
      glBlendFunc(GL_SRC_ALPHA, GL_SRC_ALPHA);
    } else if (src == D3DBLEND_BOTHINVSRCALPHA) {
      glBlendFunc(GL_ONE_MINUS_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
      glBlendFunc((GLenum)d3d_gl_blend_factor(src),
                  (GLenum)d3d_gl_blend_factor(dst));
    }
  } else {
    glDisable(GL_BLEND);
  }

  /* D3D's front face is clockwise; rendering with y flipped (render targets
   * keep row 0 at the top, like DirectDraw surfaces) mirrors the winding. */
  glFrontFace(GL_CCW);
  if (rs[D3DRS_CULLMODE] == D3DCULL_NONE) {
    glDisable(GL_CULL_FACE);
  } else {
    glEnable(GL_CULL_FACE);
    glCullFace(rs[D3DRS_CULLMODE] == D3DCULL_CW ? GL_FRONT : GL_BACK);
  }

  glPolygonMode(GL_FRONT_AND_BACK,
                (GLenum)d3d_gl_fill_mode(rs[D3DRS_FILLMODE]));
  if (rs[D3DRS_DITHERENABLE]) glEnable(GL_DITHER);
  else glDisable(GL_DITHER);

  if (rs[D3DRS_ZBIAS]) {
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, (GLfloat)(int32_t)rs[D3DRS_ZBIAS]);
  } else {
    glDisable(GL_POLYGON_OFFSET_FILL);
  }

  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  for (uint32_t i = 0; i < D3DMAXUSERCLIPPLANES; ++i) {
    if (rs[D3DRS_CLIPPLANEENABLE] & (1u << i)) {
      glEnable(GL_CLIP_DISTANCE0 + (GLenum)i);
    } else {
      glDisable(GL_CLIP_DISTANCE0 + (GLenum)i);
    }
  }

  if (rt) {
    /* Row 0 of a render target is the top row (gfx.h convention shared with
     * ddraw), so D3D's top-left viewport origin maps straight to GL y. */
    GLint vy = (GLint)state->viewport.y;
    glViewport((GLint)state->viewport.x, vy,
               (GLsizei)state->viewport.width,
               (GLsizei)state->viewport.height);
  }
}

static void upload_uniforms(struct program_entry* e,
                            const struct d3d_device_state* state) {
  struct d3d_mat4 world_view;
  /* D3D row-vector order: world then view.  Normals need the inverse of
   * this combined transform in the GL column-vector representation. */
  d3d_mat4_multiply(&world_view, &state->world[0], &state->view);

  /* The D3D matrix is row-major for row vectors.  glUniformMatrix4fv with
   * transpose=GL_FALSE reads the array column-major, which applies exactly
   * the transpose GLSL needs: (v * M) == M^T * v.  Do not transpose here. */
  if (e->u_proj >= 0) {
    struct d3d_mat4 vp;
    d3d_mat4_multiply(&vp, &state->view, &state->projection);
    glUniformMatrix4fv(e->u_proj, 1, GL_FALSE, vp.m);
  }
  if (e->u_world >= 0) {
    glUniformMatrix4fv(e->u_world, 4, GL_FALSE, &state->world[0].m[0]);
  }
  if (e->u_view >= 0) {
    glUniformMatrix4fv(e->u_view, 1, GL_FALSE, state->view.m);
  }
  if (e->u_normal_cam >= 0) {
    float n[9];
    d3d_mat4_normal_matrix_gl(&world_view, n);
    glUniformMatrix3fv(e->u_normal_cam, 1, GL_FALSE, n);
  }
  if (e->u_viewport >= 0) {
    glUniform4f(e->u_viewport, (GLfloat)state->viewport.x,
                (GLfloat)state->viewport.y, (GLfloat)state->viewport.width,
                (GLfloat)state->viewport.height);
  }
  if (e->u_zrange >= 0) {
    glUniform2f(e->u_zrange, state->viewport.min_z, state->viewport.max_z);
  }
  for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i) {
    if (e->u_texmat[i] < 0) continue;
    glUniformMatrix4fv(e->u_texmat[i], 1, GL_FALSE,
                       state->texture_matrix[i].m);
  }

  float lpos[8][4], ldir[8][4], ldiff[8][4], lspec[8][4], lamb[8][4];
  float latt[8][4], lspot[8][4];
  for (uint32_t i = 0; i < D3DMAX_LIGHTS; ++i) {
    const struct d3d_light7_g* l = &state->light[i];
    float p[4] = {l->position.x, l->position.y, l->position.z, 1.0f};
    d3d_mat4_transform(&state->view, p, lpos[i]);
    float dvec[4] = {l->direction.x, l->direction.y, l->direction.z, 0.0f};
    d3d_mat4_transform(&state->view, dvec, ldir[i]);
    ldiff[i][0] = l->diffuse.r; ldiff[i][1] = l->diffuse.g;
    ldiff[i][2] = l->diffuse.b; ldiff[i][3] = l->diffuse.a;
    lspec[i][0] = l->specular.r; lspec[i][1] = l->specular.g;
    lspec[i][2] = l->specular.b; lspec[i][3] = l->specular.a;
    lamb[i][0] = l->ambient.r; lamb[i][1] = l->ambient.g;
    lamb[i][2] = l->ambient.b; lamb[i][3] = l->ambient.a;
    latt[i][0] = l->attenuation0; latt[i][1] = l->attenuation1;
    latt[i][2] = l->attenuation2; latt[i][3] = l->range;
    lspot[i][0] = cosf(l->theta * 0.5f);
    lspot[i][1] = cosf(l->phi * 0.5f);
    lspot[i][2] = l->falloff;
    lspot[i][3] = 0.0f;
  }
  if (e->u_light_pos >= 0) glUniform4fv(e->u_light_pos, 8, &lpos[0][0]);
  if (e->u_light_dir >= 0) glUniform4fv(e->u_light_dir, 8, &ldir[0][0]);
  if (e->u_light_diffuse >= 0) glUniform4fv(e->u_light_diffuse, 8, &ldiff[0][0]);
  if (e->u_light_specular >= 0)
    glUniform4fv(e->u_light_specular, 8, &lspec[0][0]);
  if (e->u_light_ambient >= 0) glUniform4fv(e->u_light_ambient, 8, &lamb[0][0]);
  if (e->u_light_atten >= 0) glUniform4fv(e->u_light_atten, 8, &latt[0][0]);
  if (e->u_light_spot >= 0) glUniform4fv(e->u_light_spot, 8, &lspot[0][0]);

  const struct d3d_material7_g* m = &state->material;
  if (e->u_mat_diffuse >= 0)
    glUniform4f(e->u_mat_diffuse, m->diffuse.r, m->diffuse.g, m->diffuse.b,
                m->diffuse.a);
  if (e->u_mat_ambient >= 0)
    glUniform4f(e->u_mat_ambient, m->ambient.r, m->ambient.g, m->ambient.b,
                m->ambient.a);
  if (e->u_mat_specular >= 0)
    glUniform4f(e->u_mat_specular, m->specular.r, m->specular.g, m->specular.b,
                m->specular.a);
  if (e->u_mat_emissive >= 0)
    glUniform4f(e->u_mat_emissive, m->emissive.r, m->emissive.g, m->emissive.b,
                m->emissive.a);
  if (e->u_mat_power >= 0) glUniform1f(e->u_mat_power, m->power);
  const uint32_t* rs = state->render_state;
  float global_ambient[4];
  d3d_color_to_rgba(rs[D3DRS_AMBIENT], global_ambient);
  if (e->u_global_ambient >= 0)
    glUniform4fv(e->u_global_ambient, 1, global_ambient);

  float f;
  memcpy(&f, &rs[D3DRS_FOGTABLESTART], sizeof(f));
  if (e->u_fog_start >= 0) glUniform1f(e->u_fog_start, f);
  memcpy(&f, &rs[D3DRS_FOGTABLEEND], sizeof(f));
  if (e->u_fog_end >= 0) glUniform1f(e->u_fog_end, f);
  memcpy(&f, &rs[D3DRS_FOGTABLEDENSITY], sizeof(f));
  if (e->u_fog_density >= 0) glUniform1f(e->u_fog_density, f);
  float fogc[4];
  d3d_color_to_rgba(rs[D3DRS_FOGCOLOR], fogc);
  if (e->u_fog_color >= 0) glUniform3f(e->u_fog_color, fogc[0], fogc[1], fogc[2]);
  if (e->u_alpha_ref >= 0)
    glUniform1f(e->u_alpha_ref, (GLfloat)(rs[D3DRS_ALPHAREF] & 0xFFu) / 255.0f);
  float tf[4];
  d3d_color_to_rgba(rs[D3DRS_TEXTUREFACTOR], tf);
  if (e->u_tfactor >= 0) glUniform4fv(e->u_tfactor, 1, tf);

  float planes[6][4];
  for (int i = 0; i < 6; ++i)
    memcpy(planes[i], state->clip_plane[i], sizeof(planes[i]));
  if (e->u_clip_plane >= 0) glUniform4fv(e->u_clip_plane, 6, &planes[0][0]);

  for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i) {
    if (e->u_tex[i] >= 0) glUniform1i(e->u_tex[i], i);
  }

  struct sab_surface* s0 = surface_for(state->texture_va[0]);
  bool color_key = rs[D3DRS_COLORKEYENABLE] && s0 && s0->has_color_key;
  if (e->u_color_key >= 0) glUniform1i(e->u_color_key, color_key ? 1 : 0);
  if (e->u_key_color >= 0) {
    float kc[4] = {0, 0, 0, 1};
    if (s0 && s0->has_color_key) surface_color_rgba(s0, s0->color_key, kc);
    glUniform3f(e->u_key_color, kc[0], kc[1], kc[2]);
  }
  if (e->u_key_epsilon >= 0) glUniform1f(e->u_key_epsilon, 2.0f / 255.0f);
}

static void bind_textures(const struct d3d_device_state* state,
                          uint32_t stages) {
  /* Upload first: ddraw's upload owns its own GL state and may bind its
   * texture to any unit.  Bind our units only after every upload. */
  for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i) {
    struct sab_surface* s = surface_for(state->texture_va[i]);
    if (s && (s->sync == SAB_SYNC_CPU_NEWER || s->gl_tex == 0))
      sab_surface_upload(s);
  }
  for (uint32_t i = 0; i < D3DMAX_TEXTURE_STAGES; ++i) {
    struct sab_surface* s = surface_for(state->texture_va[i]);
    GLuint tex = g_white_texture;
    if (s && s->gl_tex) tex = s->gl_tex;
    glActiveTexture(GL_TEXTURE0 + (GLenum)i);
    glBindTexture(GL_TEXTURE_2D, tex);
    if (i < stages) set_tex_stream_parameters(state, i);
  }
  glActiveTexture(GL_TEXTURE0);
}

bool d3d_gl_draw(struct d3d_device_state* state, uint32_t primitive,
                 const struct d3d_vertex_stream* stream, uint32_t indices_va,
                 uint32_t index_count) {
  if (!stream || !stream->vertex_count ||
      stream->vertex_count > D3DMAXNUMVERTICES ||
      index_count > D3DMAXNUMVERTICES)
    return false;
  if (index_count && !indices_va) return false;
  const uint32_t min_vertices = d3d_primitive_min_vertices(primitive);
  const GLenum mode = (GLenum)d3d_gl_primitive(primitive);
  if (!min_vertices || mode == 0) return false;

  uint32_t draw_count = indices_va ? index_count : stream->vertex_count;
  if (primitive == D3DPT_LINELIST) draw_count -= draw_count % 2;
  if (primitive == D3DPT_TRIANGLELIST) draw_count -= draw_count % 3;
  if (draw_count < min_vertices) return false;

  uint32_t target_va = state->render_target_va ? state->render_target_va
                                               : state->original_render_target_va;
  struct sab_surface* rt = surface_for(target_va);
  if (!rt) return false;

  sab_gfx_make_current();
  if (!ensure_objects()) return false;
  sab_surface_bind_render_target(rt);

  struct d3d_shader_key key;
  d3d_shader_key_from_state(state, &stream->layout, &key);
  const uint64_t hash = d3d_shader_key_hash(&key);
  struct program_entry* e = get_program(&key, hash);
  if (!e) return false;

  struct gpu_vertex* verts = ensure_vertex_capacity(stream->vertex_count);
  if (!verts) return false;
  for (uint32_t i = 0; i < stream->vertex_count; ++i) {
    if (!fill_vertex(&verts[i], stream, i)) return false;
  }

  uint16_t* indices = NULL;
  if (indices_va) {
    indices = (uint16_t*)malloc((size_t)draw_count * sizeof(uint16_t));
    if (!indices) return false;
    for (uint32_t i = 0; i < draw_count; ++i) {
      uint16_t v = sab_rd16(indices_va + i * 2u);
      if (v >= stream->vertex_count) {
        free(indices);
        return false;
      }
      indices[i] = v;
    }
  }

  glUseProgram(e->program);
  upload_uniforms(e, state);
  bind_textures(state, key.stage_count);
  /* Texture uploads run ddraw code that may have changed framebuffer,
   * program or pipeline state.  Re-assert everything after it. */
  sab_surface_bind_render_target(rt);
  apply_render_state(state, rt);
  glUseProgram(e->program);

  glBindVertexArray(g_vao);
  glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
  glBufferData(GL_ARRAY_BUFFER,
               (GLsizeiptr)(stream->vertex_count * sizeof(struct gpu_vertex)),
               verts, GL_STREAM_DRAW);
  const GLsizei stride = (GLsizei)sizeof(struct gpu_vertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride,
                        (const void*)offsetof(struct gpu_vertex, position));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride,
                        (const void*)offsetof(struct gpu_vertex, normal));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                        (const void*)offsetof(struct gpu_vertex, diffuse));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
                        (const void*)offsetof(struct gpu_vertex, specular));
  for (uint32_t i = 0; i < D3DMAX_TEXCOORDS; ++i) {
    glEnableVertexAttribArray((GLuint)(4 + i));
    glVertexAttribPointer((GLuint)(4 + i), 4, GL_FLOAT, GL_FALSE, stride,
                          (const void*)(offsetof(struct gpu_vertex, texcoord) +
                                        (size_t)i * 4 * sizeof(float)));
  }
  glEnableVertexAttribArray(12);
  glVertexAttribPointer(12, 4, GL_FLOAT, GL_FALSE, stride,
                        (const void*)offsetof(struct gpu_vertex, weights));
  glEnableVertexAttribArray(13);
  glVertexAttribPointer(13, 1, GL_FLOAT, GL_FALSE, stride,
                        (const void*)offsetof(struct gpu_vertex, weight4));

  glProvokingVertex(GL_FIRST_VERTEX_CONVENTION);

  if (indices) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 (GLsizeiptr)(draw_count * sizeof(uint16_t)), indices,
                 GL_STREAM_DRAW);
    glDrawElements(mode, (GLsizei)draw_count, GL_UNSIGNED_SHORT, NULL);
    free(indices);
  } else {
    glDrawArrays(mode, 0, (GLsizei)draw_count);
  }

  glBindVertexArray(0);
  glUseProgram(0);
  if (rt->kind != SAB_SURF_ZBUFFER) rt->sync = SAB_SYNC_GPU_NEWER;
  return true;
}

bool d3d_gl_clear(struct d3d_device_state* state, uint32_t flags,
                  uint32_t color, float z, uint32_t stencil,
                  uint32_t rect_count, const struct d3d_rect_g* rects) {
  uint32_t target_va = state->render_target_va ? state->render_target_va
                                               : state->original_render_target_va;
  struct sab_surface* rt = surface_for(target_va);
  if (!rt) return false;
  sab_gfx_make_current();
  sab_surface_bind_render_target(rt);

  GLbitfield bits = 0;
  if (flags & D3DCLEAR_TARGET) bits |= GL_COLOR_BUFFER_BIT;
  if (flags & D3DCLEAR_ZBUFFER) bits |= GL_DEPTH_BUFFER_BIT;
  if (flags & D3DCLEAR_STENCIL) bits |= GL_STENCIL_BUFFER_BIT;
  if (!bits) return true;

  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDepthMask(GL_TRUE);
  glStencilMask(0xFFu);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);

  float rgba[4];
  d3d_color_to_rgba(color, rgba);
  glClearColor(rgba[0], rgba[1], rgba[2], rgba[3]);
  glClearDepth((GLdouble)z);
  glClearStencil((GLint)stencil);

  if (!rect_count || !rects) {
    glClear(bits);
  } else {
    glEnable(GL_SCISSOR_TEST);
    for (uint32_t i = 0; i < rect_count; ++i) {
      const struct d3d_rect_g* r = &rects[i];
      int32_t left = r->left, right = r->right;
      int32_t top = r->top, bottom = r->bottom;
      if (left < 0) left = 0;
      if (top < 0) top = 0;
      if (right > (int32_t)rt->width) right = (int32_t)rt->width;
      if (bottom > (int32_t)rt->height) bottom = (int32_t)rt->height;
      if (right <= left || bottom <= top) continue;
      glScissor(left, top, right - left, bottom - top);
      glClear(bits);
    }
    glDisable(GL_SCISSOR_TEST);
  }
  if (flags & D3DCLEAR_TARGET) rt->sync = SAB_SYNC_GPU_NEWER;
  return true;
}

/* ── Pixel conversion for Load ────────────────────────────────────────── */

static void read_surface_pixel(const struct sab_surface* s, int32_t x, int32_t y,
                               uint8_t out[4]) {
  out[0] = out[1] = out[2] = 0;
  out[3] = 255;
  if (!s || !s->pixels || x < 0 || y < 0 || x >= (int32_t)s->width ||
      y >= (int32_t)s->height)
    return;
  const uint8_t* p = s->pixels + (size_t)y * s->pitch;
  switch (s->format) {
    case SAB_FMT_RGB565: {
      uint16_t v;
      memcpy(&v, p + (size_t)x * 2, 2);
      out[0] = (uint8_t)(((v >> 11) & 0x1Fu) * 255u / 31u);
      out[1] = (uint8_t)(((v >> 5) & 0x3Fu) * 255u / 63u);
      out[2] = (uint8_t)((v & 0x1Fu) * 255u / 31u);
      break;
    }
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555: {
      uint16_t v;
      memcpy(&v, p + (size_t)x * 2, 2);
      out[0] = (uint8_t)(((v >> 10) & 0x1Fu) * 255u / 31u);
      out[1] = (uint8_t)(((v >> 5) & 0x1Fu) * 255u / 31u);
      out[2] = (uint8_t)((v & 0x1Fu) * 255u / 31u);
      out[3] = s->format == SAB_FMT_ARGB1555 && !(v & 0x8000u) ? 0 : 255;
      break;
    }
    case SAB_FMT_ARGB4444: {
      uint16_t v;
      memcpy(&v, p + (size_t)x * 2, 2);
      out[0] = (uint8_t)(((v >> 8) & 0xFu) * 17u);
      out[1] = (uint8_t)(((v >> 4) & 0xFu) * 17u);
      out[2] = (uint8_t)((v & 0xFu) * 17u);
      out[3] = (uint8_t)(((v >> 12) & 0xFu) * 17u);
      break;
    }
    case SAB_FMT_PAL8:
      out[0] = out[1] = out[2] = p[(size_t)x];
      break;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888: {
      const uint32_t* q = (const uint32_t*)(p + (size_t)x * 4);
      uint32_t v;
      memcpy(&v, q, 4);
      out[2] = (uint8_t)(v & 0xFFu);
      out[1] = (uint8_t)((v >> 8) & 0xFFu);
      out[0] = (uint8_t)((v >> 16) & 0xFFu);
      out[3] = s->format == SAB_FMT_XRGB8888 ? 255 : (uint8_t)((v >> 24) & 0xFFu);
      break;
    }
    default:
      break;
  }
}

static void write_surface_pixel(struct sab_surface* s, int32_t x, int32_t y,
                                const uint8_t rgba[4]) {
  if (!s || !s->pixels || x < 0 || y < 0 || x >= (int32_t)s->width ||
      y >= (int32_t)s->height)
    return;
  uint8_t* p = s->pixels + (size_t)y * s->pitch;
  switch (s->format) {
    case SAB_FMT_RGB565: {
      uint16_t v = (uint16_t)(((rgba[0] >> 3) << 11) | ((rgba[1] >> 2) << 5) |
                              (rgba[2] >> 3));
      memcpy(p + (size_t)x * 2, &v, 2);
      break;
    }
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555: {
      uint16_t v = (uint16_t)(((rgba[0] >> 3) << 10) | ((rgba[1] >> 3) << 5) |
                              (rgba[2] >> 3) | ((rgba[3] >> 7) << 15));
      memcpy(p + (size_t)x * 2, &v, 2);
      break;
    }
    case SAB_FMT_ARGB4444: {
      uint16_t v = (uint16_t)(((rgba[0] >> 4) << 8) | ((rgba[1] >> 4) << 4) |
                              (rgba[2] >> 4) | ((rgba[3] >> 4) << 12));
      memcpy(p + (size_t)x * 2, &v, 2);
      break;
    }
    case SAB_FMT_PAL8: {
      p[(size_t)x] = (uint8_t)((rgba[0] * 77u + rgba[1] * 150u + rgba[2] * 29u) >> 8);
      break;
    }
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888: {
      uint32_t v = ((uint32_t)rgba[2]) | ((uint32_t)rgba[1] << 8) |
                   ((uint32_t)rgba[0] << 16) | ((uint32_t)rgba[3] << 24);
      memcpy(p + (size_t)x * 4, &v, 4);
      break;
    }
    default:
      break;
  }
}

bool d3d_gl_load(struct d3d_device_state* state, uint32_t dst_va, int32_t dst_x,
                 int32_t dst_y, uint32_t src_va,
                 const struct d3d_rect_g* src_rect) {
  (void)state;
  struct sab_surface* dst = surface_for(dst_va);
  struct sab_surface* src = surface_for(src_va);
  if (!dst || !src || !dst->pixels || !src->pixels) return false;
  sab_gfx_make_current();
  if (src->sync == SAB_SYNC_GPU_NEWER) sab_surface_download(src);

  int32_t sx = 0, sy = 0;
  int32_t w = (int32_t)src->width, h = (int32_t)src->height;
  if (src_rect) {
    sx = src_rect->left;
    sy = src_rect->top;
    w = src_rect->right - src_rect->left;
    h = src_rect->bottom - src_rect->top;
  }
  for (int32_t y = 0; y < h; ++y) {
    for (int32_t x = 0; x < w; ++x) {
      uint8_t rgba[4];
      read_surface_pixel(src, sx + x, sy + y, rgba);
      write_surface_pixel(dst, dst_x + x, dst_y + y, rgba);
    }
  }
  dst->sync = SAB_SYNC_CPU_NEWER;
  return true;
}

void d3d_gl_preload(uint32_t surface_va) {
  struct sab_surface* s = surface_for(surface_va);
  if (!s) return;
  if (s->sync != SAB_SYNC_CPU_NEWER && s->gl_tex != 0) return;
  sab_gfx_make_current();
  sab_surface_upload(s);
}

void d3d_gl_shutdown(void) {
  sab_gfx_make_current();
  destroy_programs();
  if (g_white_texture) glDeleteTextures(1, &g_white_texture);
  if (g_ibo) glDeleteBuffers(1, &g_ibo);
  if (g_vbo) glDeleteBuffers(1, &g_vbo);
  if (g_vao) glDeleteVertexArrays(1, &g_vao);
  g_white_texture = g_ibo = g_vbo = g_vao = 0;
  free(g_vertices);
  g_vertices = NULL;
  g_vertex_capacity = 0;
}
