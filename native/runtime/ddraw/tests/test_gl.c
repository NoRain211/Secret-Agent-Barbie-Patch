/* OpenGL presentation path. The test needs a real GL 3.3 context; under SDL's
 * dummy driver (the normal headless CI case) it exits 77 so CTest reports a
 * skip. */
#include <stdio.h>
#include <string.h>

#include "ddraw_internal.h"
#include "sab/testsupport.h"

static SDL_Window* g_window;

SDL_Window* sab_main_window(void) { return g_window; }

int main(void) {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    fprintf(stderr, "test_gl: SDL_Init failed: %s\n", SDL_GetError());
    return 77;
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  g_window = SDL_CreateWindow("sab-ddraw test", 320, 240, SDL_WINDOW_OPENGL);
  if (g_window == NULL) {
    fprintf(stderr, "test_gl: no OpenGL window (%s), skipping\n", SDL_GetError());
    SDL_Quit();
    return 77;
  }
  SDL_GLContext probe = SDL_GL_CreateContext(g_window);
  if (probe == NULL) {
    fprintf(stderr, "test_gl: no OpenGL 3.3 context (%s), skipping\n",
            SDL_GetError());
    SDL_DestroyWindow(g_window);
    SDL_Quit();
    return 77;
  }
  SDL_GL_MakeCurrent(g_window, probe);
  const char* version = (const char*)glGetString(GL_VERSION);
  if (version == NULL) {
    SDL_GL_DestroyContext(probe);
    SDL_DestroyWindow(g_window);
    SDL_Quit();
    return 77;
  }
  printf("test_gl: GL %s\n", version);
  SDL_GL_DestroyContext(probe);

  sab_test_init();
  sab_register_ddraw();
  uint32_t create_ex = sab_lookup_export("DDRAW.DLL", "DirectDrawCreateEx", 0);
  uint32_t iid = sab_guest_alloc(16, 4);
  memcpy(SAB_G2H(iid), SAB_IID_IDirectDraw7.b, 16);
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_call(create_ex, 4, 0, out, iid, 0) == SAB_DD_OK);
  uint32_t ddraw = sab_rd32(out);
  SAB_CHECK(ddraw != 0);

  uint32_t desc = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  struct sab_dd_surfacedesc2* d = (struct sab_dd_surfacedesc2*)SAB_G2H(desc);
  memset(d, 0, sizeof(*d));
  d->dwSize = sizeof(*d);
  d->dwFlags = SAB_DDSD_CAPS | SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT |
               SAB_DDSD_PIXELFORMAT;
  d->dwWidth = 8;
  d->dwHeight = 6;
  d->ddsCaps.dwCaps = SAB_DDSCAPS_OFFSCREENPLAIN;
  sab_dd_format_to_ddpf(SAB_FMT_RGB565, 0, &d->ddpfPixelFormat);
  uint32_t surf_out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_CREATESURFACE, 3, desc, surf_out, 0) ==
            SAB_DD_OK);
  uint32_t surf = sab_rd32(surf_out);
  struct sab_surface* s = sab_surface_from_guest(surf);
  SAB_CHECK(s != NULL);

  /* Fill the CPU copy, upload and read it back through GL. */
  for (uint32_t y = 0; y < s->height; ++y)
    for (uint32_t x = 0; x < s->width; ++x) {
      uint16_t p = (uint16_t)((x << 8) | (y << 3) | 0x1234);
      memcpy(s->pixels + y * s->pitch + x * 2, &p, 2);
    }
  uint8_t expected[8 * 6 * 2];
  memcpy(expected, s->pixels, sizeof(expected));
  sab_surface_upload(s);
  SAB_CHECK(s->gl_tex != 0);
  memset(s->pixels, 0, s->height * s->pitch);
  sab_surface_download(s);
  SAB_CHECK(memcmp(expected, s->pixels, sizeof(expected)) == 0);

  /* A render-target bind followed by a clear must be visible after download. */
  sab_surface_bind_render_target(s);
  SAB_CHECK(s->gl_fbo != 0);
  glBindFramebuffer(GL_FRAMEBUFFER, s->gl_fbo);
  glViewport(0, 0, 8, 6);
  glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  sab_surface_download(s);
  for (uint32_t i = 0; i < 8u * 6u; ++i) {
    uint16_t p;
    memcpy(&p, s->pixels + (i % 8) * 2 + (i / 8) * s->pitch, 2);
    SAB_CHECK(p == 0xF800);
  }

  /* Attach a Z buffer and make sure the depth attachment completes. */
  uint32_t zdesc = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  struct sab_dd_surfacedesc2* zd = (struct sab_dd_surfacedesc2*)SAB_G2H(zdesc);
  memset(zd, 0, sizeof(*zd));
  zd->dwSize = sizeof(*zd);
  zd->dwFlags = SAB_DDSD_CAPS | SAB_DDSD_WIDTH | SAB_DDSD_HEIGHT;
  zd->dwWidth = 8;
  zd->dwHeight = 6;
  zd->ddsCaps.dwCaps = SAB_DDSCAPS_ZBUFFER;
  uint32_t zout = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_CREATESURFACE, 3, zdesc, zout, 0) ==
            SAB_DD_OK);
  uint32_t zsurf = sab_rd32(zout);
  SAB_CHECK(sab_test_com_call(surf, SAB_S7_ADDATTACHEDSURFACE, 1, zsurf) == SAB_DD_OK);
  SAB_CHECK(s->attached_z != NULL);
  sab_surface_bind_render_target(s);
  SAB_CHECK(s->gl_fbo != 0);

  /* Presentation must not crash and must letterbox without changing the mode. */
  sab_gfx_make_current();
  sab_gfx_present_surface(s);
  uint8_t rgba[4 * 4 * 4];
  for (uint32_t i = 0; i < 4 * 4; ++i) {
    rgba[i * 4 + 0] = (uint8_t)(i * 16);
    rgba[i * 4 + 1] = 0x40;
    rgba[i * 4 + 2] = 0x80;
    rgba[i * 4 + 3] = 0xFF;
  }
  sab_gfx_present_rgba(rgba, 4, 4, 4 * 4);

  /* runtime/d3d leaves its state bound in the shared context. With culling
   * of counter-clockwise front faces (the game's CULLMODE CW), a 1x1
   * scissor and a closed color mask, presentation must still show the frame
   * (it went black in the game before ddraw reset this state). */
  glEnable(GL_CULL_FACE);
  glFrontFace(GL_CCW);
  glCullFace(GL_FRONT);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 1, 1);
  glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  uint8_t solid[4 * 4 * 4];
  for (uint32_t i = 0; i < 4 * 4; ++i) {
    solid[i * 4 + 0] = 0x20;
    solid[i * 4 + 1] = 0xC0;
    solid[i * 4 + 2] = 0x60;
    solid[i * 4 + 3] = 0xFF;
  }
  sab_gfx_present_rgba(solid, 4, 4, 4 * 4);
  /* Reading the window back is unreliable on virtual displays, so check that
   * presentation reset the state that hid the frame. */
  GLboolean mask[4] = {GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE};
  glGetBooleanv(GL_COLOR_WRITEMASK, mask);
  SAB_CHECK(!glIsEnabled(GL_CULL_FACE));
  SAB_CHECK(!glIsEnabled(GL_SCISSOR_TEST));
  SAB_CHECK(!glIsEnabled(GL_STENCIL_TEST));
  SAB_CHECK(mask[0] && mask[1] && mask[2] && mask[3]);
  uint32_t w = 0, h = 0, bpp = 0;
  sab_gfx_display_mode(&w, &h, &bpp);
  SAB_CHECK(w == 640 && h == 480 && bpp == 16);

  SAB_CHECK(sab_test_com_call(surf, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(zsurf, SAB_S7_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(ddraw, SAB_DD7_RELEASE, 0) == 0);
  sab_ddraw_delete_all_surfaces();

  SDL_GL_DestroyContext(SDL_GL_GetCurrentContext());
  SDL_DestroyWindow(g_window);
  SDL_Quit();
  printf("test_gl: all checks passed\n");
  return 0;
}
