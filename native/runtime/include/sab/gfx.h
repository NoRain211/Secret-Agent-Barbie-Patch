/* Graphics contract shared by runtime/user32 (window), runtime/ddraw
 * (surfaces, GL context, presentation), runtime/d3d (Direct3D 7 rendering)
 * and runtime/video (AVI playback).
 *
 * Ownership:
 *   user32 creates the one SDL window (CreateWindowExA) and pumps events.
 *   ddraw owns the OpenGL 3.3 core context, every surface, and presentation.
 *   d3d renders into ddraw surfaces through the functions below.
 *   video presents decoded frames through sab_gfx_present_rgba.
 */
#ifndef SAB_GFX_H
#define SAB_GFX_H

#include <stdbool.h>
#include <stdint.h>

#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Window (implemented by runtime/user32) ────────────────────────────── */
/* The game's main window, or NULL before CreateWindowExA. */
SDL_Window* sab_main_window(void);
/* Guest HWND value handed to the game for the main window. */
uint32_t sab_main_hwnd(void);
/* Drains pending SDL events: translates them into guest window messages
 * and forwards each to sab_input_handle_event. Called by PeekMessageA and by
 * any module that blocks (for example video during MCI_WAIT playback). */
void sab_pump_events(void);
/* Posts a message to the guest window's queue, like PostMessageA (hwnd 0 =
 * main window). Used by modules that notify the game asynchronously, e.g.
 * MM_MCINOTIFY from CD audio playback. */
void sab_post_guest_message(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam);

/* ── Input (implemented by runtime/dinput) ─────────────────────────────── */
/* Receives every SDL event pumped by user32 (keyboard, mouse, gamepad,
 * focus), so DirectInput devices can report state and buffered data. */
void sab_input_handle_event(const SDL_Event* event);

/* ── Surfaces (implemented by runtime/ddraw) ───────────────────────────── */
enum sab_pixel_format {
  SAB_FMT_UNKNOWN = 0,
  SAB_FMT_RGB565,   /* 16 bpp, the game's display format */
  SAB_FMT_XRGB1555,
  SAB_FMT_ARGB1555,
  SAB_FMT_ARGB4444,
  SAB_FMT_XRGB8888,
  SAB_FMT_ARGB8888,
  SAB_FMT_PAL8,
  SAB_FMT_Z16,
  SAB_FMT_Z24S8,
  SAB_FMT_Z32,
};

enum sab_surface_kind {
  SAB_SURF_PRIMARY,
  SAB_SURF_BACKBUFFER,
  SAB_SURF_OFFSCREEN,
  SAB_SURF_TEXTURE,
  SAB_SURF_ZBUFFER,
};

/* Which copy of the pixels is current. */
enum sab_surface_sync {
  SAB_SYNC_BOTH = 0,
  SAB_SYNC_CPU_NEWER, /* `pixels` was written (Lock/Unlock, Blt, GDI) */
  SAB_SYNC_GPU_NEWER, /* the GL texture was rendered to */
};

struct sab_surface {
  uint32_t guest_iface; /* guest VA of the IDirectDrawSurface7 object */
  enum sab_surface_kind kind;
  enum sab_pixel_format format;
  uint32_t width, height;
  uint32_t pitch;  /* bytes per row of `pixels` */
  uint8_t* pixels; /* host copy, pitch * height bytes */
  uint32_t caps;   /* DDSCAPS2 dwCaps as requested */
  bool has_color_key;
  uint32_t color_key; /* source color key in `format` */
  uint32_t mip_levels;
  struct sab_surface* attached_back; /* flip chain / attached back buffer */
  struct sab_surface* attached_z;    /* attached depth buffer */
  enum sab_surface_sync sync;
  GLuint gl_tex; /* RGBA8 (color) or depth texture, created lazily */
  GLuint gl_fbo; /* for render targets, created lazily */
};

/* Maps an IDirectDrawSurface7 (or IDirectDrawSurface/IDirect3DTexture2
 * alias of the same object) guest VA to its surface, or NULL. */
struct sab_surface* sab_surface_from_guest(uint32_t iface_va);
/* Maps an HDC returned by IDirectDrawSurface7::GetDC to its surface, or NULL
 * when the DC is not a DirectDraw DC. runtime/user32 uses this to draw GDI
 * text into the surface's pixels. DirectDraw DC handles are 0x00DC0001 and
 * up; user32 must not allocate GDI DC handles in 0x00DC0000-0x00DCFFFF. */
struct sab_surface* sab_surface_from_dc(uint32_t dc);

/* Makes the GL texture current with `pixels` (converting the format). */
void sab_surface_upload(struct sab_surface* s);
/* Makes `pixels` current with the GL texture (read back, convert). */
void sab_surface_download(struct sab_surface* s);
/* Binds `s` (and its attached depth buffer) as the GL draw framebuffer. */
void sab_surface_bind_render_target(struct sab_surface* s);

/* Makes the shared GL context current on the calling thread. */
void sab_gfx_make_current(void);
/* Logical display mode set by IDirectDraw7::SetDisplayMode (default 640x480x16). */
void sab_gfx_display_mode(uint32_t* width, uint32_t* height, uint32_t* bpp);
/* Presents a surface to the window, scaled to fit with the aspect ratio kept. */
void sab_gfx_present_surface(struct sab_surface* s);
/* Presents a host RGBA8888 image (video frames). */
void sab_gfx_present_rgba(const void* pixels, uint32_t width, uint32_t height, uint32_t pitch);

#ifdef __cplusplus
}
#endif
#endif
