#define SDL_MAIN_HANDLED
#include "fake_gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sab/guest.h"

#define FAKE_MAX_SURFACES 64

static struct sab_surface* g_surfaces[FAKE_MAX_SURFACES];
static int g_surface_count;
static SDL_Window* g_window;
static SDL_GLContext g_context;
static uint32_t g_display_w = 640, g_display_h = 480, g_display_bpp = 16;
static uint32_t g_surface_vtable;

static void fake_surface_addref_bridge(void) {
  uint32_t this_va = ARG(0);
  uint32_t count = sab_rd32(this_va + 4);
  sab_wr32(this_va + 4, count + 1);
  g_eax = count + 1;
}

static void fake_surface_release_bridge(void) {
  uint32_t this_va = ARG(0);
  uint32_t count = sab_rd32(this_va + 4);
  if (count) count--;
  sab_wr32(this_va + 4, count);
  g_eax = count;
}

static void fake_surface_query_bridge(void) {
  g_eax = 0x80004002u;
}

static void ensure_surface_vtable(void) {
  if (g_surface_vtable) return;
  static const struct sab_com_method methods[3] = {
      {"FakeSurface::QueryInterface", fake_surface_query_bridge, 12},
      {"FakeSurface::AddRef", fake_surface_addref_bridge, 4},
      {"FakeSurface::Release", fake_surface_release_bridge, 4},
  };
  g_surface_vtable = sab_guest_alloc(12, 4);
  if (!g_surface_vtable) return;
  for (size_t i = 0; i < 3; ++i) {
    sab_wr32(g_surface_vtable + (uint32_t)i * 4,
             sab_register_host_fn(methods[i].name, methods[i].fn,
                                  methods[i].arg_bytes));
  }
}

static uint32_t bytes_per_pixel(enum sab_pixel_format f) {
  switch (f) {
    case SAB_FMT_RGB565:
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
    case SAB_FMT_ARGB4444:
    case SAB_FMT_Z16:
      return 2;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
    case SAB_FMT_Z32:
    case SAB_FMT_Z24S8:
      return 4;
    case SAB_FMT_PAL8:
      return 1;
    default:
      return 4;
  }
}

struct sab_surface* fake_surface_add(uint32_t iface_va,
                                     enum sab_surface_kind kind,
                                     enum sab_pixel_format format,
                                     uint32_t width, uint32_t height) {
  if (g_surface_count >= FAKE_MAX_SURFACES || !width || !height) return NULL;
  struct sab_surface* s = (struct sab_surface*)calloc(1, sizeof(*s));
  if (!s) return NULL;
  s->guest_iface = iface_va;
  s->kind = kind;
  s->format = format;
  s->width = width;
  s->height = height;
  s->pitch = width * bytes_per_pixel(format);
  s->pixels = (uint8_t*)calloc(1, (size_t)s->pitch * height);
  s->sync = SAB_SYNC_BOTH;
  s->mip_levels = 1;
  if (!s->pixels) {
    free(s);
    return NULL;
  }
  if (iface_va) {
    ensure_surface_vtable();
    sab_wr32(iface_va, g_surface_vtable);
    sab_wr32(iface_va + 4, 1);
  }
  g_surfaces[g_surface_count++] = s;
  return s;
}

static void fake_write_rgba(struct sab_surface* s, uint32_t x, uint32_t y,
                            const uint8_t rgba[4]) {
  if (!s || !s->pixels || x >= s->width || y >= s->height) return;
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
    case SAB_FMT_PAL8:
      p[x] = (uint8_t)((rgba[0] * 77u + rgba[1] * 150u + rgba[2] * 29u) >> 8);
      break;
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

void fake_surface_read_rgba(const struct sab_surface* s, uint32_t x, uint32_t y,
                            uint8_t out[4]) {
  out[0] = out[1] = out[2] = 0;
  out[3] = 255;
  if (!s || !s->pixels || x >= s->width || y >= s->height) return;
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
      out[0] = out[1] = out[2] = p[x];
      break;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888: {
      uint32_t v;
      memcpy(&v, p + (size_t)x * 4, 4);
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

static void fake_read_rgba(const struct sab_surface* s, uint32_t x, uint32_t y,
                           uint8_t out[4]) {
  fake_surface_read_rgba(s, x, y, out);
}

static bool ensure_texture(struct sab_surface* s) {
  if (s->gl_tex) return true;
  if (s->format == SAB_FMT_PAL8 || s->format == SAB_FMT_Z16 ||
      s->format == SAB_FMT_Z24S8 || s->format == SAB_FMT_Z32)
    return false;
  glGenTextures(1, &s->gl_tex);
  if (!s->gl_tex) return false;
  glBindTexture(GL_TEXTURE_2D, s->gl_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  uint8_t* rgba = (uint8_t*)malloc((size_t)s->width * s->height * 4);
  if (!rgba) return false;
  for (uint32_t y = 0; y < s->height; ++y) {
    for (uint32_t x = 0; x < s->width; ++x) {
      fake_read_rgba(s, x, y, rgba + ((size_t)y * s->width + x) * 4);
    }
  }
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)s->width,
               (GLsizei)s->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  free(rgba);
  return true;
}

void sab_surface_upload(struct sab_surface* s) {
  if (!s || !g_context) return;
  if (!ensure_texture(s)) return;
  uint8_t* rgba = (uint8_t*)malloc((size_t)s->width * s->height * 4);
  if (!rgba) return;
  for (uint32_t y = 0; y < s->height; ++y) {
    for (uint32_t x = 0; x < s->width; ++x) {
      fake_read_rgba(s, x, y, rgba + ((size_t)y * s->width + x) * 4);
    }
  }
  glBindTexture(GL_TEXTURE_2D, s->gl_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)s->width,
                  (GLsizei)s->height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  free(rgba);
  s->sync = SAB_SYNC_BOTH;
}

void sab_surface_download(struct sab_surface* s) {
  if (!s || !g_context || !s->gl_fbo) return;
  glBindFramebuffer(GL_FRAMEBUFFER, s->gl_fbo);
  uint8_t* rgba = (uint8_t*)malloc((size_t)s->width * s->height * 4);
  if (!rgba) return;
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, (GLsizei)s->width, (GLsizei)s->height, GL_RGBA,
               GL_UNSIGNED_BYTE, rgba);
  /* Like runtime/ddraw: texture/framebuffer row 0 is the surface's top row
   * (d3d renders with y flipped), so rows copy straight across. */
  for (uint32_t y = 0; y < s->height; ++y) {
    for (uint32_t x = 0; x < s->width; ++x) {
      fake_write_rgba(s, x, y, rgba + ((size_t)y * s->width + x) * 4);
    }
  }
  free(rgba);
  s->sync = SAB_SYNC_BOTH;
}

static bool ensure_fbo(struct sab_surface* s) {
  if (s->gl_fbo) return true;
  if (!ensure_texture(s)) return false;
  glGenFramebuffers(1, &s->gl_fbo);
  if (!s->gl_fbo) return false;
  glBindFramebuffer(GL_FRAMEBUFFER, s->gl_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         s->gl_tex, 0);
  if (s->attached_z) {
    struct sab_surface* z = s->attached_z;
    if (!z->gl_tex) {
      glGenRenderbuffers(1, &z->gl_tex);
      glBindRenderbuffer(GL_RENDERBUFFER, z->gl_tex);
      if (z->format == SAB_FMT_Z24S8 || z->format == SAB_FMT_Z32) {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
                              (GLsizei)z->width, (GLsizei)z->height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                  GL_RENDERBUFFER, z->gl_tex);
      } else {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16,
                              (GLsizei)z->width, (GLsizei)z->height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                  GL_RENDERBUFFER, z->gl_tex);
      }
    } else {
      if (z->format == SAB_FMT_Z24S8 || z->format == SAB_FMT_Z32) {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                  GL_RENDERBUFFER, z->gl_tex);
      } else {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                  GL_RENDERBUFFER, z->gl_tex);
      }
    }
  }
  GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    sab_log("fake gfx: framebuffer incomplete (0x%x)", status);
    return false;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  s->sync = SAB_SYNC_GPU_NEWER;
  return true;
}

void sab_surface_bind_render_target(struct sab_surface* s) {
  if (!s || !g_context) return;
  if (!ensure_fbo(s)) return;
  glBindFramebuffer(GL_FRAMEBUFFER, s->gl_fbo);
}

struct sab_surface* sab_surface_from_guest(uint32_t iface_va) {
  for (int i = 0; i < g_surface_count; ++i) {
    if (g_surfaces[i]->guest_iface == iface_va) return g_surfaces[i];
  }
  return NULL;
}

void sab_gfx_make_current(void) {
  if (g_window && g_context) SDL_GL_MakeCurrent(g_window, g_context);
}

void sab_gfx_display_mode(uint32_t* width, uint32_t* height, uint32_t* bpp) {
  if (width) *width = g_display_w;
  if (height) *height = g_display_h;
  if (bpp) *bpp = g_display_bpp;
}

void sab_gfx_present_surface(struct sab_surface* s) { (void)s; }
void sab_gfx_present_rgba(const void* pixels, uint32_t width, uint32_t height,
                          uint32_t pitch) {
  (void)pixels;
  (void)width;
  (void)height;
  (void)pitch;
}

SDL_Window* sab_main_window(void) { return g_window; }
uint32_t sab_main_hwnd(void) { return 1; }
void sab_pump_events(void) {}
void sab_input_handle_event(const SDL_Event* event) { (void)event; }

static bool try_gl_init(const char* driver) {
  if (driver) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, driver);
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    sab_log("fake gfx: SDL_Init(%s) failed: %s", driver ? driver : "default",
            SDL_GetError());
    return false;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 0);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  g_window = SDL_CreateWindow("sab-d3d-test", 64, 64,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!g_window) {
    sab_log("fake gfx: SDL_CreateWindow(%s) failed: %s",
            driver ? driver : "default", SDL_GetError());
    SDL_Quit();
    return false;
  }
  g_context = SDL_GL_CreateContext(g_window);
  if (!g_context) {
    sab_log("fake gfx: SDL_GL_CreateContext(%s) failed: %s",
            driver ? driver : "default", SDL_GetError());
    SDL_DestroyWindow(g_window);
    g_window = NULL;
    SDL_Quit();
    return false;
  }
  SDL_GL_MakeCurrent(g_window, g_context);
  const char* version = (const char*)glGetString(GL_VERSION);
  if (!version || SDL_GL_GetCurrentContext() == NULL) {
    SDL_GL_DestroyContext(g_context);
    g_context = NULL;
    SDL_DestroyWindow(g_window);
    g_window = NULL;
    SDL_Quit();
    return false;
  }
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  if (major < 3 || (major == 3 && minor < 3)) {
    sab_log("fake gfx: GL %d.%d is too old", major, minor);
    SDL_GL_DestroyContext(g_context);
    g_context = NULL;
    SDL_DestroyWindow(g_window);
    g_window = NULL;
    SDL_Quit();
    return false;
  }
  return true;
}

bool fake_gfx_init(void) {
  if (g_context) return true;
  if (try_gl_init("offscreen")) return true;
  g_window = NULL;
  g_context = NULL;
  if (try_gl_init("x11")) return true;
  g_window = NULL;
  g_context = NULL;
  if (try_gl_init(NULL)) return true;
  return false;
}

void fake_gfx_shutdown(void) {
  for (int i = 0; i < g_surface_count; ++i) {
    struct sab_surface* s = g_surfaces[i];
    if (s->gl_fbo) glDeleteFramebuffers(1, &s->gl_fbo);
    if (s->gl_tex) {
      if (s->kind == SAB_SURF_ZBUFFER)
        glDeleteRenderbuffers(1, &s->gl_tex);
      else
        glDeleteTextures(1, &s->gl_tex);
    }
    free(s->pixels);
    free(s);
  }
  g_surface_count = 0;
  if (g_context) SDL_GL_DestroyContext(g_context);
  if (g_window) SDL_DestroyWindow(g_window);
  g_context = NULL;
  g_window = NULL;
  SDL_Quit();
}
