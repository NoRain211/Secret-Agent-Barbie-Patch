/* OpenGL 3.3 presentation and surface texturing for DirectDraw.
 *
 * The GL context is created lazily on the window user32 owns. When there is
 * no window or no GL 3.3 context (headless builds, SDL's dummy driver), every
 * entry point degrades to a no-op so the game logic and tests still run.
 */
#include "ddraw_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
  bool attempted;
  bool failed;
  bool ready;
  SDL_Window* window;
  SDL_GLContext context;
  GLuint program;
  GLuint vao;
  GLuint present_tex;
  uint32_t present_w, present_h;
  uint8_t* scratch;
  size_t scratch_size;
} g_gl;

static const char* k_vertex_shader =
    "#version 330 core\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "  v_uv = p;\n"
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char* k_fragment_shader =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "out vec4 frag;\n"
    "uniform sampler2D u_tex;\n"
    "void main() { frag = texture(u_tex, vec2(v_uv.x, 1.0 - v_uv.y)); }\n";

static GLuint compile_shader(GLenum type, const char* source) {
  GLuint shader = glCreateShader(type);
  if (shader == 0) return 0;
  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    GLsizei len = 0;
    glGetShaderInfoLog(shader, sizeof(log), &len, log);
    sab_log("ddraw: shader compile failed: %.*s", (int)len, log);
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

static uint8_t* scratch_reserve(size_t size) {
  if (size <= g_gl.scratch_size) return g_gl.scratch;
  uint8_t* p = (uint8_t*)realloc(g_gl.scratch, size);
  if (p == NULL) return NULL;
  g_gl.scratch = p;
  g_gl.scratch_size = size;
  return p;
}

static bool ensure_gl(void) {
  if (g_gl.ready) return true;
  if (g_gl.failed) return false;
  if (g_gl.attempted) return false;

  SDL_Window* window = sab_main_window();
  if (window == NULL) return false; /* user32 has not created it yet */

  g_gl.attempted = true;
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

  SDL_GLContext context = SDL_GL_CreateContext(window);
  if (context == NULL) {
    sab_log("ddraw: no OpenGL 3.3 context (%s); presentation disabled",
            SDL_GetError());
    g_gl.failed = true;
    return false;
  }
  if (!SDL_GL_MakeCurrent(window, context)) {
    sab_log("ddraw: SDL_GL_MakeCurrent failed: %s", SDL_GetError());
    SDL_GL_DestroyContext(context);
    g_gl.failed = true;
    return false;
  }
  SDL_GL_SetSwapInterval(1);

  GLuint vs = compile_shader(GL_VERTEX_SHADER, k_vertex_shader);
  GLuint fs = compile_shader(GL_FRAGMENT_SHADER, k_fragment_shader);
  GLuint program = 0;
  if (vs && fs) {
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
      char log[512];
      GLsizei len = 0;
      glGetProgramInfoLog(program, sizeof(log), &len, log);
      sab_log("ddraw: shader link failed: %.*s", (int)len, log);
      glDeleteProgram(program);
      program = 0;
    }
  }
  if (vs) glDeleteShader(vs);
  if (fs) glDeleteShader(fs);
  if (program == 0) {
    SDL_GL_DestroyContext(context);
    g_gl.failed = true;
    return false;
  }

  glGenVertexArrays(1, &g_gl.vao);

  g_gl.window = window;
  g_gl.context = context;
  g_gl.program = program;
  g_gl.ready = true;
  const char* version = (const char*)glGetString(GL_VERSION);
  sab_log("ddraw: OpenGL %s", version ? version : "(unknown)");
  return true;
}

bool sab_ddraw_gl_alive(void) { return g_gl.ready; }

void sab_gfx_make_current(void) {
  if (ensure_gl()) SDL_GL_MakeCurrent(g_gl.window, g_gl.context);
}

static struct sab_ddraw_surface* wrapper_of(struct sab_surface* s) {
  return (struct sab_ddraw_surface*)s;
}

static void upload_texture(struct sab_surface* s) {
  if (!ensure_gl() || s == NULL || s->pixels == NULL) return;
  if (s->format == SAB_FMT_Z16 || s->format == SAB_FMT_Z24S8 ||
      s->format == SAB_FMT_Z32)
    return; /* depth surfaces are attached to the FBO, not sampled as colour */
  uint32_t bytes = sab_dd_pixel_bytes(s->format);
  if (bytes == 0 || s->width == 0 || s->height == 0) return;
  struct sab_ddraw_surface* o = wrapper_of(s);
  if (o->palette_obj != 0)
    sab_ddraw_palette_entries(o->palette_obj, o->palette_argb, &o->has_palette);
  size_t need = (size_t)s->width * s->height * 4;
  uint8_t* rgba = scratch_reserve(need);
  if (rgba == NULL) return;

  sab_dd_convert_to_rgba(s->pixels, s->pitch, s->width, s->height, s->format,
                         s->has_color_key, s->color_key,
                         o->has_palette ? o->palette_argb : NULL, rgba);

  if (s->gl_tex == 0) glGenTextures(1, &s->gl_tex);
  if (s->gl_tex == 0) return;
  glBindTexture(GL_TEXTURE_2D, s->gl_tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (o->gl_tex_w != s->width || o->gl_tex_h != s->height) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)s->width, (GLsizei)s->height,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    o->gl_tex_w = s->width;
    o->gl_tex_h = s->height;
  } else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)s->width, (GLsizei)s->height,
                    GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  }
  s->sync = SAB_SYNC_BOTH;
}

void sab_ddraw_gl_upload(struct sab_surface* s) { upload_texture(s); }

void sab_ddraw_gl_download(struct sab_surface* s) {
  if (!ensure_gl() || s == NULL || s->pixels == NULL || s->gl_tex == 0) return;
  if (s->format == SAB_FMT_Z16 || s->format == SAB_FMT_Z24S8 ||
      s->format == SAB_FMT_Z32)
    return;
  size_t need = (size_t)s->width * s->height * 4;
  uint8_t* rgba = scratch_reserve(need);
  if (rgba == NULL) return;
  glBindTexture(GL_TEXTURE_2D, s->gl_tex);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  struct sab_ddraw_surface* o = wrapper_of(s);
  sab_dd_convert_from_rgba(rgba, s->width, s->height, s->format,
                           o->has_palette ? o->palette_argb : NULL, s->pixels,
                           s->pitch);
  s->sync = SAB_SYNC_BOTH;
}

static struct sab_ddraw_surface* depth_surface(struct sab_surface* s) {
  struct sab_ddraw_surface* o = wrapper_of(s);
  if (s->attached_z != NULL) return wrapper_of(s->attached_z);
  if (o->chain_parent != NULL && o->chain_parent->pub.attached_z != NULL)
    return wrapper_of(o->chain_parent->pub.attached_z);
  return NULL;
}

static bool ensure_depth_texture(struct sab_surface* color, struct sab_surface* z) {
  if (z == NULL) return false;
  uint32_t w = color->width ? color->width : z->width;
  uint32_t h = color->height ? color->height : z->height;
  if (w == 0 || h == 0) return false;
  if (z->gl_tex != 0) return true;
  GLint internal;
  GLenum format, type;
  switch (z->format) {
    case SAB_FMT_Z16:
      internal = GL_DEPTH_COMPONENT16;
      format = GL_DEPTH_COMPONENT;
      type = GL_UNSIGNED_SHORT;
      break;
    case SAB_FMT_Z24S8:
      internal = GL_DEPTH24_STENCIL8;
      format = GL_DEPTH_STENCIL;
      type = GL_UNSIGNED_INT_24_8;
      break;
    case SAB_FMT_Z32:
      internal = GL_DEPTH_COMPONENT32F;
      format = GL_DEPTH_COMPONENT;
      type = GL_FLOAT;
      break;
    default: return false;
  }
  glGenTextures(1, &z->gl_tex);
  if (z->gl_tex == 0) return false;
  glBindTexture(GL_TEXTURE_2D, z->gl_tex);
  glTexImage2D(GL_TEXTURE_2D, 0, internal, (GLsizei)w, (GLsizei)h, 0, format, type,
               NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return true;
}

static void bind_render_target(struct sab_surface* s) {
  if (!ensure_gl() || s == NULL) return;
  if (s->format == SAB_FMT_Z16 || s->format == SAB_FMT_Z24S8 ||
      s->format == SAB_FMT_Z32)
    return;
  if (s->gl_tex == 0 || s->sync == SAB_SYNC_CPU_NEWER) upload_texture(s);
  if (s->gl_tex == 0) return;

  struct sab_ddraw_surface* z = depth_surface(s);
  struct sab_surface* zpub = z != NULL ? &z->pub : NULL;
  if (s->gl_fbo != 0 && wrapper_of(s)->gl_fbo_depth != zpub) {
    glDeleteFramebuffers(1, &s->gl_fbo);
    s->gl_fbo = 0;
  }
  if (s->gl_fbo == 0) {
    glGenFramebuffers(1, &s->gl_fbo);
    if (s->gl_fbo == 0) return;
    glBindFramebuffer(GL_FRAMEBUFFER, s->gl_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           s->gl_tex, 0);
    if (z != NULL && ensure_depth_texture(s, &z->pub)) {
      GLenum attachment = z->pub.format == SAB_FMT_Z24S8
                              ? GL_DEPTH_STENCIL_ATTACHMENT
                              : GL_DEPTH_ATTACHMENT;
      glFramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D,
                             z->pub.gl_tex, 0);
    }
    wrapper_of(s)->gl_fbo_depth = zpub;
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
      sab_log("ddraw: framebuffer incomplete (0x%x) for %ux%u surface", status,
              s->width, s->height);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDeleteFramebuffers(1, &s->gl_fbo);
      s->gl_fbo = 0;
      wrapper_of(s)->gl_fbo_depth = NULL;
      return;
    }
  } else {
    glBindFramebuffer(GL_FRAMEBUFFER, s->gl_fbo);
  }
  glViewport(0, 0, (GLsizei)s->width, (GLsizei)s->height);
  s->sync = SAB_SYNC_GPU_NEWER;
}

void sab_ddraw_gl_bind_target(struct sab_surface* s) { bind_render_target(s); }

static void draw_texture(GLuint texture, uint32_t width, uint32_t height) {
  int win_w = 0, win_h = 0;
  SDL_GetWindowSizeInPixels(g_gl.window, &win_w, &win_h);
  if (win_w <= 0 || win_h <= 0) SDL_GetWindowSize(g_gl.window, &win_w, &win_h);
  if (win_w <= 0 || win_h <= 0) return;

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  /* runtime/d3d shares this context and leaves its pipeline state bound
   * (culling, scissor, stencil, masks...); reset everything the full-screen
   * triangle depends on. */
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_POLYGON_OFFSET_FILL);
  for (GLenum i = 0; i < 8; ++i) glDisable(GL_CLIP_DISTANCE0 + i);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glViewport(0, 0, win_w, win_h);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

  if (width > 0 && height > 0) {
    double scale = (double)win_w / (double)width;
    double sy = (double)win_h / (double)height;
    if (sy < scale) scale = sy;
    int vw = (int)((double)width * scale + 0.5);
    int vh = (int)((double)height * scale + 0.5);
    if (vw < 1) vw = 1;
    if (vh < 1) vh = 1;
    glViewport((win_w - vw) / 2, (win_h - vh) / 2, vw, vh);
  }

  glUseProgram(g_gl.program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glUniform1i(glGetUniformLocation(g_gl.program, "u_tex"), 0);
  glBindVertexArray(g_gl.vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glUseProgram(0);
  SDL_GL_SwapWindow(g_gl.window);
}

void sab_ddraw_gl_present(struct sab_surface* s) {
  if (!ensure_gl() || s == NULL || s->pixels == NULL) return;
  if (s->format == SAB_FMT_Z16 || s->format == SAB_FMT_Z24S8 ||
      s->format == SAB_FMT_Z32)
    return;
  if (s->gl_tex == 0 || s->sync == SAB_SYNC_CPU_NEWER) upload_texture(s);
  if (s->gl_tex == 0) return;
  draw_texture(s->gl_tex, s->width, s->height);
}

void sab_gfx_present_surface(struct sab_surface* s) { sab_ddraw_gl_present(s); }

void sab_gfx_present_rgba(const void* pixels, uint32_t width, uint32_t height,
                          uint32_t pitch) {
  if (!ensure_gl() || pixels == NULL || width == 0 || height == 0) return;
  if (pitch < width * 4) pitch = width * 4;

  uint8_t* packed = NULL;
  if (pitch % 4 != 0) {
    packed = (uint8_t*)malloc((size_t)width * height * 4);
    if (packed == NULL) return;
    for (uint32_t y = 0; y < height; ++y)
      memcpy(packed + (size_t)y * width * 4, (const uint8_t*)pixels + (size_t)y * pitch,
             (size_t)width * 4);
    pixels = packed;
    pitch = width * 4;
  }

  if (g_gl.present_tex == 0) glGenTextures(1, &g_gl.present_tex);
  if (g_gl.present_tex == 0) {
    free(packed);
    return;
  }
  glBindTexture(GL_TEXTURE_2D, g_gl.present_tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)(pitch / 4));
  if (g_gl.present_w != width || g_gl.present_h != height) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)width, (GLsizei)height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    g_gl.present_w = width;
    g_gl.present_h = height;
  } else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)width, (GLsizei)height,
                    GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  }
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  draw_texture(g_gl.present_tex, width, height);
  free(packed);
}

void sab_ddraw_gl_destroy_surface(struct sab_surface* s) {
  if (!g_gl.ready || s == NULL) return;
  SDL_GL_MakeCurrent(g_gl.window, g_gl.context);
  if (s->gl_fbo != 0) {
    glDeleteFramebuffers(1, &s->gl_fbo);
    s->gl_fbo = 0;
  }
  if (s->gl_tex != 0) {
    glDeleteTextures(1, &s->gl_tex);
    s->gl_tex = 0;
  }
}
