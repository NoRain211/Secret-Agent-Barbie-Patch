/* DirectDraw surfaces: creation, the IDirectDrawSurface7 interface (plus the
 * v1 and IDirect3DTexture2 aliases), CPU blitting, locking and flipping. */
#include "ddraw_internal.h"

#include <stdlib.h>
#include <string.h>

#define IFACE_MAP_CAP 8192u
#define IFACE_MAP_MASK (IFACE_MAP_CAP - 1u)
#define IFACE_TOMBSTONE 0xFFFFFFFFu

static uint32_t g_iface_keys[IFACE_MAP_CAP];
static struct sab_ddraw_surface* g_iface_values[IFACE_MAP_CAP];
static struct sab_ddraw_surface* g_surfaces;
static uint32_t g_surface_id;
static uint32_t g_primary_va;
static uint32_t g_next_dc = 0x00DC0001u;

static uint32_t iface_hash(uint32_t va) {
  return (va * 2654435761u) >> 8 & IFACE_MAP_MASK;
}

static void iface_insert(uint32_t va, struct sab_ddraw_surface* s) {
  if (va == 0) return;
  uint32_t i = iface_hash(va);
  for (uint32_t n = 0; n < IFACE_MAP_CAP; ++n) {
    uint32_t key = g_iface_keys[i];
    if (key == 0 || key == IFACE_TOMBSTONE) {
      g_iface_keys[i] = va;
      g_iface_values[i] = s;
      return;
    }
    i = (i + 1) & IFACE_MAP_MASK;
  }
}

static struct sab_ddraw_surface* iface_lookup(uint32_t va) {
  if (va == 0) return NULL;
  uint32_t i = iface_hash(va);
  for (uint32_t n = 0; n < IFACE_MAP_CAP; ++n) {
    uint32_t key = g_iface_keys[i];
    if (key == 0) return NULL;
    if (key == va) return g_iface_values[i];
    i = (i + 1) & IFACE_MAP_MASK;
  }
  return NULL;
}

static void iface_remove(uint32_t va) {
  if (va == 0) return;
  uint32_t i = iface_hash(va);
  for (uint32_t n = 0; n < IFACE_MAP_CAP; ++n) {
    uint32_t key = g_iface_keys[i];
    if (key == 0) return;
    if (key == va) {
      g_iface_keys[i] = IFACE_TOMBSTONE;
      g_iface_values[i] = NULL;
      return;
    }
    i = (i + 1) & IFACE_MAP_MASK;
  }
}

struct sab_ddraw_surface* sab_ddraw_surface_from_this(uint32_t iface_va) {
  return iface_lookup(iface_va);
}

struct sab_surface* sab_surface_from_guest(uint32_t iface_va) {
  struct sab_ddraw_surface* s = iface_lookup(iface_va);
  return s ? &s->pub : NULL;
}

/* ── Guest descriptor helpers ─────────────────────────────────────────── */
static bool desc_read(uint32_t va, struct sab_dd_surfacedesc2* out) {
  if (va == 0) return false;
  uint32_t size = sab_rd32(va);
  if (size < sizeof(struct sab_dd_surfacedesc1)) return false;
  memset(out, 0, sizeof(*out));
  memcpy(out, SAB_G2H(va), size < sizeof(*out) ? size : sizeof(*out));
  return true;
}

static void desc_write(uint32_t va, const struct sab_dd_surfacedesc2* d) {
  if (va == 0) return;
  uint32_t size = sab_rd32(va);
  if (size == 0 || size > sizeof(*d)) size = sizeof(*d);
  memcpy(SAB_G2H(va), d, size);
}

static void desc1_write(uint32_t va, const struct sab_dd_surfacedesc2* d) {
  if (va == 0) return;
  struct sab_dd_surfacedesc1 out;
  memset(&out, 0, sizeof(out));
  out.dwSize = sizeof(out);
  out.dwFlags = d->dwFlags;
  out.dwHeight = d->dwHeight;
  out.dwWidth = d->dwWidth;
  out.lPitch = d->lPitch;
  out.dwBackBufferCount = d->dwBackBufferCount;
  out.dwMipMapCount = d->dwMipMapCount;
  out.dwAlphaBitDepth = d->dwAlphaBitDepth;
  out.dwReserved = d->dwReserved;
  out.lpSurface = d->lpSurface;
  out.ddckCKDestOverlay = d->ddckCKDestOverlay;
  out.ddckCKDestBlt = d->ddckCKDestBlt;
  out.ddckCKSrcOverlay = d->ddckCKSrcOverlay;
  out.ddckCKSrcBlt = d->ddckCKSrcBlt;
  out.ddpfPixelFormat = d->ddpfPixelFormat;
  out.ddsCaps = d->ddsCaps.dwCaps;
  uint32_t size = sab_rd32(va);
  if (size == 0 || size > sizeof(out)) size = sizeof(out);
  memcpy(SAB_G2H(va), &out, size);
}

static uint32_t align4(uint32_t v) { return (v + 3u) & ~3u; }

static enum sab_pixel_format display_pixel_format(void) {
  switch (sab_ddraw_display_bpp()) {
    case 8: return SAB_FMT_PAL8;
    case 16: return SAB_FMT_RGB565;
    case 24: return SAB_FMT_XRGB8888;
    case 32: return SAB_FMT_XRGB8888;
    default: return SAB_FMT_RGB565;
  }
}

static enum sab_pixel_format z_format_from_desc(const struct sab_dd_surfacedesc2* d) {
  if (d->dwFlags & SAB_DDSD_ZBUFFERBITDEPTH) {
    uint32_t bits = d->dwAlphaBitDepth;
    if (bits <= 16) return SAB_FMT_Z16;
    if (bits == 24) return SAB_FMT_Z24S8;
    if (bits >= 32) return SAB_FMT_Z32;
  }
  if (d->ddpfPixelFormat.dwFlags & SAB_DDPF_ZBUFFER) {
    enum sab_pixel_format f = sab_dd_format_from_ddpf(&d->ddpfPixelFormat);
    if (f != SAB_FMT_UNKNOWN) return f;
  }
  return SAB_FMT_Z16;
}

static void surface_caps(struct sab_ddraw_surface* o, uint32_t* caps);

static void surface_desc(const struct sab_ddraw_surface* o,
                         struct sab_dd_surfacedesc2* d) {
  memset(d, 0, sizeof(*d));
  d->dwSize = sizeof(*d);
  d->dwFlags = SAB_DDSD_CAPS | SAB_DDSD_HEIGHT | SAB_DDSD_WIDTH | SAB_DDSD_PITCH |
               SAB_DDSD_PIXELFORMAT;
  d->dwHeight = o->pub.height;
  d->dwWidth = o->pub.width;
  d->lPitch = (int32_t)o->pub.pitch;
  if (o->pub.kind == SAB_SURF_PRIMARY && o->pub.attached_back != NULL) {
    d->dwFlags |= SAB_DDSD_BACKBUFFERCOUNT;
    d->dwBackBufferCount = 1;
  }
  if (o->mip_levels > 1) {
    d->dwFlags |= SAB_DDSD_MIPMAPCOUNT;
    d->dwMipMapCount = o->mip_levels;
  }
  sab_dd_format_to_ddpf(o->pub.format, 0, &d->ddpfPixelFormat);
  uint32_t caps;
  surface_caps((struct sab_ddraw_surface*)o, &caps);
  d->ddsCaps.dwCaps = caps;
  d->ddsCaps.dwCaps2 = 0;
  d->ddsCaps.dwCaps3 = 0;
  d->ddsCaps.dwCaps4 = 0;
}

static void surface_caps(struct sab_ddraw_surface* o, uint32_t* caps) {
  *caps = o->pub.caps;
  if (!(o->pub.caps & SAB_DDSCAPS_SYSTEMMEMORY))
    *caps |= SAB_DDSCAPS_VIDEOMEMORY | SAB_DDSCAPS_LOCALVIDMEM;
}

static void surface_pixel_format(const struct sab_ddraw_surface* o,
                                 struct sab_dd_pixelformat* pf) {
  sab_dd_format_to_ddpf(o->pub.format, 0, pf);
}

/* ── Object creation and destruction ──────────────────────────────────── */
static struct sab_ddraw_surface* surface_alloc(uint32_t width, uint32_t height,
                                               enum sab_pixel_format format,
                                               uint32_t caps,
                                               enum sab_surface_kind kind,
                                               uint32_t mip_levels) {
  uint32_t bytes = sab_dd_pixel_bytes(format);
  if (bytes == 0 || width == 0 || height == 0) return NULL;
  uint32_t pitch = align4(width * bytes);
  uint64_t size64 = (uint64_t)pitch * height;
  if (size64 == 0 || size64 > (uint64_t)0x20000000u) return NULL;
  uint32_t guest = sab_guest_alloc((uint32_t)size64, 64);
  if (guest == 0) return NULL;

  struct sab_ddraw_surface* o = (struct sab_ddraw_surface*)calloc(1, sizeof(*o));
  if (o == NULL) return NULL;
  o->pub.guest_iface = 0;
  o->pub.kind = kind;
  o->pub.format = format;
  o->pub.width = width;
  o->pub.height = height;
  o->pub.pitch = pitch;
  o->pub.pixels = (uint8_t*)SAB_G2H(guest);
  o->pub.caps = caps;
  o->pub.has_color_key = false;
  o->pub.color_key = 0;
  o->pub.mip_levels = mip_levels ? mip_levels : 1;
  o->pub.attached_back = NULL;
  o->pub.attached_z = NULL;
  o->pub.sync = SAB_SYNC_CPU_NEWER;
  o->pub.gl_tex = 0;
  o->pub.gl_fbo = 0;
  o->refs = 1;
  o->owns_pixels = true;
  o->pixel_guest_va = guest;
  o->requested_caps = caps;
  o->mip_levels = o->pub.mip_levels;
  o->next = g_surfaces;
  g_surfaces = o;
  return o;
}

/* Method tables are defined at the bottom of this file. */
extern const struct sab_com_method sab_ddraw_surface7_methods[SAB_S7_METHOD_COUNT];
extern const struct sab_com_method sab_ddraw_surface1_methods[SAB_S1_METHOD_COUNT];
extern const struct sab_com_method sab_ddraw_texture2_methods[SAB_T2_METHOD_COUNT];

static bool surface_register_ifaces(struct sab_ddraw_surface* o) {
  static uint32_t cache7, cache1, cachetex;
  uint32_t vt7 = sab_ddraw_vtable(sab_ddraw_surface7_methods, SAB_S7_METHOD_COUNT,
                                  &cache7);
  uint32_t vt1 = sab_ddraw_vtable(sab_ddraw_surface1_methods, SAB_S1_METHOD_COUNT,
                                  &cache1);
  uint32_t vtt = sab_ddraw_vtable(sab_ddraw_texture2_methods, SAB_T2_METHOD_COUNT,
                                  &cachetex);
  if (vt7 == 0 || vt1 == 0 || vtt == 0) return false;
  uint32_t id = ++g_surface_id;
  o->obj7 = sab_ddraw_object_new(vt7, 4);
  o->obj1 = sab_ddraw_object_new(vt1, 4);
  o->objtex = sab_ddraw_object_new(vtt, 4);
  if (o->obj7 == 0 || o->obj1 == 0 || o->objtex == 0) return false;
  sab_wr32(o->obj7 + 4, id);
  sab_wr32(o->obj1 + 4, id);
  sab_wr32(o->objtex + 4, id);
  o->pub.guest_iface = o->obj7;
  iface_insert(o->obj7, o);
  iface_insert(o->obj1, o);
  iface_insert(o->objtex, o);
  return true;
}

static void surface_release(struct sab_ddraw_surface* o);

static void surface_destroy(struct sab_ddraw_surface* o) {
  if (o == NULL) return;
  o->dead = true;

  struct sab_ddraw_surface* back = o->own_back;
  struct sab_ddraw_surface* z = o->own_z;
  struct sab_surface* zpub = o->pub.attached_z;
  struct sab_ddraw_surface* pixel_owner = o->pixel_owner;
  o->own_back = NULL;
  o->own_z = NULL;
  o->pixel_owner = NULL;
  o->pub.attached_back = NULL;
  o->pub.attached_z = NULL;

  if (back != NULL) {
    back->chain_parent = NULL;
    if (zpub != NULL && back->pub.attached_z == zpub && back->own_z == NULL)
      back->pub.attached_z = NULL;
  }
  if (o->chain_parent != NULL) {
    struct sab_ddraw_surface* parent = o->chain_parent;
    if (parent->pub.attached_back == &o->pub) parent->pub.attached_back = NULL;
    if (parent->own_back == o) parent->own_back = NULL;
    if (zpub != NULL && parent->pub.attached_z == zpub && parent->own_z == NULL)
      parent->pub.attached_z = NULL;
    o->chain_parent = NULL;
  }

  sab_ddraw_gl_destroy_surface(&o->pub);
  if (o->palette_obj != 0) {
    uint32_t* refs = (uint32_t*)SAB_G2H(o->palette_obj + 4);
    if (*refs > 0) --*refs;
  }
  if (o->clipper_obj != 0) {
    uint32_t* refs = (uint32_t*)SAB_G2H(o->clipper_obj + 4);
    if (*refs > 0) --*refs;
  }
  iface_remove(o->obj7);
  iface_remove(o->obj1);
  iface_remove(o->objtex);
  if (g_primary_va == o->obj7) g_primary_va = 0;

  for (struct sab_ddraw_surface** pp = &g_surfaces; *pp != NULL; pp = &(*pp)->next) {
    if (*pp == o) {
      *pp = o->next;
      break;
    }
  }

  if (z != NULL) surface_release(z);
  if (back != NULL) surface_release(back);
  if (pixel_owner != NULL) surface_release(pixel_owner);
  if (o->owns_pixels && o->pixel_guest_va != 0) sab_guest_free(o->pixel_guest_va);
  free(o);
}

static void surface_release(struct sab_ddraw_surface* o) {
  if (o == NULL || o->dead) return;
  if (o->refs > 0) o->refs -= 1;
  if (o->refs <= 0) surface_destroy(o);
}

static void surface_addref(struct sab_ddraw_surface* o) {
  if (o != NULL && !o->dead) o->refs += 1;
}

static void surface_sync_cpu(struct sab_surface* s) {
  if (s != NULL && s->sync == SAB_SYNC_GPU_NEWER) sab_ddraw_gl_download(s);
}

/* Public gfx.h entry points (GL work lives in ddraw_gl.c). */
void sab_surface_upload(struct sab_surface* s) {
  if (s != NULL) sab_ddraw_gl_upload(s);
}

void sab_surface_download(struct sab_surface* s) {
  if (s != NULL) sab_ddraw_gl_download(s);
}

void sab_surface_bind_render_target(struct sab_surface* s) {
  if (s != NULL) sab_ddraw_gl_bind_target(s);
}

uint32_t sab_ddraw_primary_va(void) { return g_primary_va; }

uint32_t sab_ddraw_gdi_surface(void) { return g_primary_va; }

static bool surface_attach(struct sab_ddraw_surface* target,
                           struct sab_ddraw_surface* attached) {
  if (target == NULL || attached == NULL) return false;
  if (attached->pub.caps & SAB_DDSCAPS_ZBUFFER) {
    if (target->own_z != NULL) return false;
    if (target->chain_parent != NULL && target->chain_parent->own_z != NULL) {
      if (&target->chain_parent->own_z->pub != &attached->pub) return false;
      target->pub.attached_z = &attached->pub;
      return true;
    }
    target->own_z = attached;
    target->pub.attached_z = &attached->pub;
    surface_addref(attached);
    if (target->pub.kind == SAB_SURF_PRIMARY && target->own_back != NULL)
      target->own_back->pub.attached_z = &attached->pub;
    if (target->chain_parent != NULL)
      target->chain_parent->pub.attached_z = &attached->pub;
    return true;
  }
  if (attached->pub.caps & SAB_DDSCAPS_BACKBUFFER) {
    if (target->own_back != NULL) return false;
    target->own_back = attached;
    target->pub.attached_back = &attached->pub;
    attached->chain_parent = target;
    surface_addref(attached);
    if (target->own_z != NULL) attached->pub.attached_z = &target->own_z->pub;
    return true;
  }
  return false;
}

static struct sab_ddraw_surface* make_surface(uint32_t w, uint32_t h,
                                              enum sab_pixel_format format,
                                              uint32_t caps,
                                              enum sab_surface_kind kind,
                                              uint32_t mip_levels,
                                              uint32_t* error) {
  struct sab_ddraw_surface* o = surface_alloc(w, h, format, caps, kind, mip_levels);
  if (o == NULL) {
    *error = SAB_DDERR_OUTOFMEMORY;
    return NULL;
  }
  if (!surface_register_ifaces(o)) {
    surface_release(o);
    *error = SAB_DDERR_OUTOFMEMORY;
    return NULL;
  }
  return o;
}

uint32_t sab_ddraw_create_surface(uint32_t desc_va, uint32_t* out_va) {
  struct sab_dd_surfacedesc2 desc;
  if (!desc_read(desc_va, &desc)) return SAB_DDERR_INVALIDPARAMS;
  if (out_va == 0) return SAB_DDERR_INVALIDPARAMS;

  uint32_t caps = desc.ddsCaps.dwCaps;
  bool primary = (caps & SAB_DDSCAPS_PRIMARYSURFACE) != 0;
  bool back = (caps & SAB_DDSCAPS_BACKBUFFER) != 0;
  bool z = (caps & SAB_DDSCAPS_ZBUFFER) != 0;
  bool texture = (caps & SAB_DDSCAPS_TEXTURE) != 0;

  uint32_t mode_w = sab_ddraw_display_width();
  uint32_t mode_h = sab_ddraw_display_height();
  uint32_t w = desc.dwWidth, h = desc.dwHeight;
  if (primary || back || z) {
    if (!(desc.dwFlags & SAB_DDSD_WIDTH) || w == 0) w = mode_w;
    if (!(desc.dwFlags & SAB_DDSD_HEIGHT) || h == 0) h = mode_h;
  }
  if (w == 0 || h == 0) return SAB_DDERR_INVALIDPARAMS;
  if (w > 16384 || h > 16384) return SAB_DDERR_INVALIDPARAMS;

  enum sab_pixel_format format;
  if (z) {
    format = z_format_from_desc(&desc);
  } else if (desc.dwFlags & SAB_DDSD_PIXELFORMAT) {
    format = sab_dd_format_from_ddpf(&desc.ddpfPixelFormat);
    if (format == SAB_FMT_UNKNOWN) return SAB_DDERR_INVALIDPIXELFORMAT;
  } else {
    format = display_pixel_format();
  }
  if (sab_dd_pixel_bytes(format) == 0) return SAB_DDERR_INVALIDPIXELFORMAT;

  enum sab_surface_kind kind = SAB_SURF_OFFSCREEN;
  if (primary)
    kind = SAB_SURF_PRIMARY;
  else if (z)
    kind = SAB_SURF_ZBUFFER;
  else if (texture)
    kind = SAB_SURF_TEXTURE;
  else if (back)
    kind = SAB_SURF_BACKBUFFER;

  uint32_t mips = 1;
  if ((desc.dwFlags & SAB_DDSD_MIPMAPCOUNT) && desc.dwMipMapCount > 0)
    mips = desc.dwMipMapCount;

  uint32_t error = SAB_DD_OK;
  struct sab_ddraw_surface* o =
      make_surface(w, h, format, caps, kind, mips, &error);
  if (o == NULL) return error;

  if (primary) {
    g_primary_va = o->obj7;
    uint32_t back_count = 0;
    if (desc.dwFlags & SAB_DDSD_BACKBUFFERCOUNT)
      back_count = desc.dwBackBufferCount;
    else if (caps & SAB_DDSCAPS_FLIP)
      back_count = 1;
    if (back_count > 1) {
      sab_log("ddraw: %u back buffers requested, using a single back buffer",
              back_count);
    }
    if (back_count > 0) {
      uint32_t back_caps = SAB_DDSCAPS_BACKBUFFER | SAB_DDSCAPS_FLIP;
      if (caps & SAB_DDSCAPS_VIDEOMEMORY) back_caps |= SAB_DDSCAPS_VIDEOMEMORY;
      struct sab_ddraw_surface* b =
          make_surface(w, h, format, back_caps, SAB_SURF_BACKBUFFER, 1, &error);
      if (b == NULL) {
        surface_release(o);
        return error;
      }
      /* surface_attach takes the reference that keeps the chain alive; the
       * creation reference is not handed to the game, so drop it. */
      bool attached_ok = surface_attach(o, b);
      surface_release(b);
      if (!attached_ok) {
        surface_release(o);
        return SAB_DDERR_SURFACEALREADYATTACHED;
      }
    }
  }

  *out_va = o->obj7;
  return SAB_DD_OK;
}

uint32_t sab_ddraw_duplicate_surface(uint32_t src_va, uint32_t* out_va) {
  struct sab_ddraw_surface* src = iface_lookup(src_va);
  if (src == NULL || out_va == 0) return SAB_DDERR_INVALIDOBJECT;
  struct sab_ddraw_surface* o =
      (struct sab_ddraw_surface*)calloc(1, sizeof(*o));
  if (o == NULL) return SAB_DDERR_OUTOFMEMORY;
  o->pub = src->pub;
  o->pub.guest_iface = 0;
  o->pub.attached_back = NULL;
  o->pub.attached_z = NULL;
  o->pub.gl_tex = 0;
  o->pub.gl_fbo = 0;
  o->refs = 1;
  o->owns_pixels = false;
  o->pixel_owner = src;
  surface_addref(src);
  o->pixel_guest_va = src->pixel_guest_va;
  o->requested_caps = src->requested_caps;
  o->mip_levels = src->mip_levels;
  o->next = g_surfaces;
  g_surfaces = o;
  if (!surface_register_ifaces(o)) {
    surface_release(o);
    return SAB_DDERR_OUTOFMEMORY;
  }
  *out_va = o->obj7;
  return SAB_DD_OK;
}

/* ── CPU blitting ─────────────────────────────────────────────────────── */
static uint32_t raw_read(const uint8_t* p, uint32_t bytes) {
  if (bytes == 1) return *p;
  if (bytes == 2) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
  }
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

static void raw_write(uint8_t* p, uint32_t bytes, uint32_t v) {
  if (bytes == 1) {
    *p = (uint8_t)v;
  } else if (bytes == 2) {
    uint16_t v16 = (uint16_t)v;
    memcpy(p, &v16, 2);
  } else {
    memcpy(p, &v, 4);
  }
}

static void fill_rect(struct sab_surface* dst, int32_t l, int32_t t, int32_t r,
                      int32_t b, uint32_t pixel) {
  uint32_t bytes = sab_dd_pixel_bytes(dst->format);
  if (bytes == 0) return;
  if (l < 0) l = 0;
  if (t < 0) t = 0;
  if (r > (int32_t)dst->width) r = (int32_t)dst->width;
  if (b > (int32_t)dst->height) b = (int32_t)dst->height;
  for (int32_t y = t; y < b; ++y) {
    uint8_t* row = dst->pixels + (size_t)y * dst->pitch;
    for (int32_t x = l; x < r; ++x) raw_write(row + (size_t)x * bytes, bytes, pixel);
  }
}

static void blt_region(struct sab_surface* dst, struct sab_surface* src,
                       int32_t odl, int32_t odt, int32_t odr, int32_t odb,
                       int32_t cdl, int32_t cdt, int32_t cdr, int32_t cdb,
                       int32_t sl, int32_t st, int32_t sr, int32_t sb,
                       bool use_key, uint32_t key, bool alpha, uint32_t alpha_const) {
  uint32_t sbytes = sab_dd_pixel_bytes(src->format);
  uint32_t dbytes = sab_dd_pixel_bytes(dst->format);
  if (sbytes == 0 || dbytes == 0) return;
  int32_t odw = odr - odl, odh = odb - odt;
  int32_t sw = sr - sl, sh = sb - st;
  if (odw <= 0 || odh <= 0 || sw <= 0 || sh <= 0) return;
  bool same_format = src->format == dst->format;
  bool stretch = odw != sw || odh != sh;
  const uint32_t* spal = ((struct sab_ddraw_surface*)src)->has_palette
                             ? ((struct sab_ddraw_surface*)src)->palette_argb
                             : NULL;
  const uint32_t* dpal = ((struct sab_ddraw_surface*)dst)->has_palette
                             ? ((struct sab_ddraw_surface*)dst)->palette_argb
                             : NULL;

  for (int32_t y = cdt; y < cdb; ++y) {
    int32_t sy = st + (int32_t)((int64_t)(y - odt) * sh / odh);
    if (sy < 0) sy = 0;
    if (sy >= (int32_t)src->height) sy = (int32_t)src->height - 1;
    const uint8_t* srow = src->pixels + (size_t)sy * src->pitch;
    uint8_t* drow = dst->pixels + (size_t)y * dst->pitch;
    for (int32_t x = cdl; x < cdr; ++x) {
      int32_t sx = sl + (int32_t)((int64_t)(x - odl) * sw / odw);
      if (sx < 0) sx = 0;
      if (sx >= (int32_t)src->width) sx = (int32_t)src->width - 1;
      uint32_t pixel = raw_read(srow + (size_t)sx * sbytes, sbytes);
      if (use_key && pixel == key) continue;
      uint8_t* d = drow + (size_t)x * dbytes;
      if (same_format && !stretch && !alpha && !use_key) {
        memcpy(d, srow + (size_t)sx * sbytes, sbytes);
      } else if (same_format && !alpha) {
        raw_write(d, dbytes, pixel);
      } else {
        uint8_t srgba[4], drgba[4];
        sab_dd_pixel_to_rgba(pixel, src->format, spal, srgba);
        if (alpha || srgba[3] != 255) {
          uint32_t a = alpha_const < 256 ? alpha_const : srgba[3];
          if (a == 0) continue;
          if (a < 255) {
            uint32_t dpixel = raw_read(d, dbytes);
            sab_dd_pixel_to_rgba(dpixel, dst->format, dpal, drgba);
            for (int i = 0; i < 3; ++i)
              srgba[i] = (uint8_t)((srgba[i] * a + drgba[i] * (255u - a)) / 255u);
            srgba[3] = 255;
          }
        }
        raw_write(d, dbytes, sab_dd_rgba_to_pixel(srgba, dst->format, dpal));
      }
    }
  }
}

static void clip_blt(int32_t* l, int32_t* t, int32_t* r, int32_t* b,
                     uint32_t width, uint32_t height) {
  if (*l < 0) *l = 0;
  if (*t < 0) *t = 0;
  if (*r > (int32_t)width) *r = (int32_t)width;
  if (*b > (int32_t)height) *b = (int32_t)height;
}

static uint32_t surface_blt(struct sab_ddraw_surface* dst, uint32_t dest_rect_va,
                            uint32_t src_surf_va, uint32_t src_rect_va,
                            uint32_t flags, uint32_t fx_va) {
  if (dst == NULL) return SAB_DDERR_INVALIDOBJECT;

  if (flags & (SAB_DDBLT_COLORFILL | SAB_DDBLT_DEPTHFILL)) {
    uint32_t color = 0;
    if (fx_va != 0) {
      uint32_t fx_size = sab_rd32(fx_va);
      if (fx_size >= 84) color = sab_rd32(fx_va + 80);
      else return SAB_DDERR_INVALIDPARAMS;
    }
    int32_t l = 0, t = 0, r = (int32_t)dst->pub.width, b = (int32_t)dst->pub.height;
    if (dest_rect_va != 0) {
      l = (int32_t)sab_rd32(dest_rect_va);
      t = (int32_t)sab_rd32(dest_rect_va + 4);
      r = (int32_t)sab_rd32(dest_rect_va + 8);
      b = (int32_t)sab_rd32(dest_rect_va + 12);
    }
    if (r <= l || b <= t) return SAB_DDERR_INVALIDRECT;
    fill_rect(&dst->pub, l, t, r, b, color);
    dst->pub.sync = SAB_SYNC_CPU_NEWER;
    return SAB_DD_OK;
  }

  struct sab_ddraw_surface* src = iface_lookup(src_surf_va);
  if (src == NULL) return SAB_DDERR_INVALIDOBJECT;
  surface_sync_cpu(&src->pub);

  int32_t sl = 0, st = 0, sr = (int32_t)src->pub.width, sb = (int32_t)src->pub.height;
  if (src_rect_va != 0) {
    sl = (int32_t)sab_rd32(src_rect_va);
    st = (int32_t)sab_rd32(src_rect_va + 4);
    sr = (int32_t)sab_rd32(src_rect_va + 8);
    sb = (int32_t)sab_rd32(src_rect_va + 12);
    if (sr <= sl || sb <= st) return SAB_DDERR_INVALIDRECT;
  }
  int32_t dl = 0, dt = 0, dr = (int32_t)dst->pub.width,
          db = (int32_t)dst->pub.height;
  if (dest_rect_va != 0) {
    dl = (int32_t)sab_rd32(dest_rect_va);
    dt = (int32_t)sab_rd32(dest_rect_va + 4);
    dr = (int32_t)sab_rd32(dest_rect_va + 8);
    db = (int32_t)sab_rd32(dest_rect_va + 12);
    if (dr <= dl || db <= dt) return SAB_DDERR_INVALIDRECT;
  } else if (src_rect_va != 0) {
    dr = dl + (sr - sl);
    db = dt + (sb - st);
  }

  bool use_key = false;
  uint32_t key = 0;
  if ((flags & SAB_DDBLT_KEYSRCOVERRIDE) && fx_va != 0 && sab_rd32(fx_va) >= 100) {
    use_key = true;
    key = sab_rd32(fx_va + 92) & (sab_dd_pixel_bytes(src->pub.format) == 1
                                      ? 0xFFu
                                      : sab_dd_pixel_bytes(src->pub.format) == 2
                                            ? 0xFFFFu
                                            : 0xFFFFFFFFu);
  } else if ((flags & SAB_DDBLT_KEYSRC) && src->pub.has_color_key) {
    use_key = true;
    key = src->pub.color_key;
  }
  bool alpha = (flags & (SAB_DDBLT_ALPHASRC | SAB_DDBLT_ALPHASRCCONSTOVERRIDE)) != 0;
  uint32_t alpha_const = 256;
  if ((flags & SAB_DDBLT_ALPHASRCCONSTOVERRIDE) && fx_va != 0 && sab_rd32(fx_va) >= 80)
    alpha_const = sab_rd32(fx_va + 76) & 0xFFu;

  int32_t cl = dl, ct = dt, cr = dr, cb = db;
  clip_blt(&cl, &ct, &cr, &cb, dst->pub.width, dst->pub.height);
  if (cl >= cr || ct >= cb) return SAB_DD_OK;
  blt_region(&dst->pub, &src->pub, dl, dt, dr, db, cl, ct, cr, cb, sl, st, sr, sb,
             use_key, key, alpha, alpha_const);
  dst->pub.sync = SAB_SYNC_CPU_NEWER;
  return SAB_DD_OK;
}

static uint32_t surface_blt_fast(struct sab_ddraw_surface* dst, int32_t x, int32_t y,
                                 uint32_t src_va, uint32_t src_rect_va,
                                 uint32_t trans) {
  if (dst == NULL) return SAB_DDERR_INVALIDOBJECT;
  struct sab_ddraw_surface* src = iface_lookup(src_va);
  if (src == NULL) return SAB_DDERR_INVALIDOBJECT;
  surface_sync_cpu(&src->pub);
  int32_t sl = 0, st = 0, sr = (int32_t)src->pub.width, sb = (int32_t)src->pub.height;
  if (src_rect_va != 0) {
    sl = (int32_t)sab_rd32(src_rect_va);
    st = (int32_t)sab_rd32(src_rect_va + 4);
    sr = (int32_t)sab_rd32(src_rect_va + 8);
    sb = (int32_t)sab_rd32(src_rect_va + 12);
    if (sr <= sl || sb <= st) return SAB_DDERR_INVALIDRECT;
  }
  bool use_key = (trans & SAB_DDBLTFAST_SRCCOLORKEY) && src->pub.has_color_key;
  int32_t dl = x, dt = y, dr = x + (sr - sl), db = y + (sb - st);
  int32_t cl = dl, ct = dt, cr = dr, cb = db;
  clip_blt(&cl, &ct, &cr, &cb, dst->pub.width, dst->pub.height);
  if (cl >= cr || ct >= cb) return SAB_DD_OK;
  blt_region(&dst->pub, &src->pub, dl, dt, dr, db, cl, ct, cr, cb, sl, st, sr, sb,
             use_key, src->pub.color_key, false, 256);
  dst->pub.sync = SAB_SYNC_CPU_NEWER;
  return SAB_DD_OK;
}

/* ── IDirectDrawSurface7 methods ──────────────────────────────────────── */
static struct sab_ddraw_surface* this_surface(void) {
  return iface_lookup(ARG(0));
}

static void surf_QueryInterface(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t riid = ARG(1), out = ARG(2);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (riid == 0 || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t result = 0;
  if (sab_dd_iid_equal(riid, &SAB_IID_IUnknown) ||
      sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawSurface7)) {
    result = o->obj7;
  } else if (sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawSurface)) {
    result = o->obj1;
  } else if (sab_dd_iid_equal(riid, &SAB_IID_IDirect3DTexture2)) {
    if (o->pub.caps & SAB_DDSCAPS_TEXTURE) result = o->objtex;
  } else if (sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawGammaControl)) {
    if (o->objgamma == 0) o->objgamma = sab_ddraw_gamma_new();
    result = o->objgamma;
    if (result != 0) ++*(uint32_t*)SAB_G2H(result + 4);
  }
  if (result == 0) {
    sab_wr32(out, 0);
    g_eax = SAB_E_NOINTERFACE;
    return;
  }
  if (result != o->objgamma) surface_addref(o);
  sab_wr32(out, result);
  g_eax = SAB_DD_OK;
}

static void surf_AddRef(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = 0;
    return;
  }
  surface_addref(o);
  g_eax = (uint32_t)o->refs;
}

static void surf_Release(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = 0;
    return;
  }
  int refs = o->refs;
  surface_release(o);
  g_eax = refs > 0 ? (uint32_t)(refs - 1) : 0;
}

static void surf_AddAttachedSurface(void) {
  struct sab_ddraw_surface* o = this_surface();
  struct sab_ddraw_surface* a = iface_lookup(ARG(1));
  if (o == NULL || a == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (!(a->pub.caps & (SAB_DDSCAPS_ZBUFFER | SAB_DDSCAPS_BACKBUFFER))) {
    g_eax = SAB_DDERR_CANNOTATTACHSURFACE;
    return;
  }
  g_eax = surface_attach(o, a) ? SAB_DD_OK : SAB_DDERR_SURFACEALREADYATTACHED;
}

static void surf_AddOverlayDirtyRect(void) {
  (void)ARG(1);
  sab_unimplemented("IDirectDrawSurface7::AddOverlayDirtyRect");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_Blt(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  g_eax = surface_blt(o, ARG(1), ARG(2), ARG(3), ARG(4), ARG(5));
}

static void surf_BltBatch(void) {
  sab_unimplemented("IDirectDrawSurface7::BltBatch");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_BltFast(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  g_eax = surface_blt_fast(o, (int32_t)ARG(1), (int32_t)ARG(2), ARG(3), ARG(4),
                           ARG(5));
}

static void surf_DeleteAttachedSurface(void) {
  struct sab_ddraw_surface* o = this_surface();
  struct sab_ddraw_surface* a = iface_lookup(ARG(2));
  if (o == NULL || a == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (o->pub.attached_back == &a->pub) {
    o->pub.attached_back = NULL;
    o->own_back = NULL;
    a->chain_parent = NULL;
    surface_release(a);
    g_eax = SAB_DD_OK;
    return;
  }
  if (o->pub.attached_z == &a->pub) {
    o->pub.attached_z = NULL;
    if (o->own_z == a) {
      o->own_z = NULL;
      surface_release(a);
    }
    g_eax = SAB_DD_OK;
    return;
  }
  g_eax = SAB_DDERR_SURFACENOTATTACHED;
}

static uint32_t enum_attached_callback(uint32_t cb, uint32_t ctx,
                                       struct sab_ddraw_surface* attached,
                                       struct sab_ddraw_surface* owner) {
  struct sab_dd_surfacedesc2 desc;
  surface_desc(attached, &desc);
  uint32_t desc_va = sab_guest_alloc(sizeof(desc), 4);
  if (desc_va == 0) return 0;
  memcpy(SAB_G2H(desc_va), &desc, sizeof(desc));
  uint32_t args[3] = {attached->obj7, desc_va, ctx};
  uint32_t ret = sab_call_guest(cb, 3, args);
  sab_guest_free(desc_va);
  (void)owner;
  return ret;
}

static void surf_EnumAttachedSurfaces(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t ctx = ARG(1), cb = ARG(2);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (cb == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (o->own_back != NULL &&
      !enum_attached_callback(cb, ctx, o->own_back, o)) {
    g_eax = SAB_DD_OK;
    return;
  }
  if (o->pub.attached_z != NULL) {
    struct sab_ddraw_surface* z = iface_lookup(o->pub.attached_z->guest_iface);
    if (z != NULL) enum_attached_callback(cb, ctx, z, o);
  }
  g_eax = SAB_DD_OK;
}

static void surf_EnumOverlayZOrders(void) {
  sab_unimplemented("IDirectDrawSurface7::EnumOverlayZOrders");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_Flip(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  struct sab_ddraw_surface* primary =
      o->pub.kind == SAB_SURF_PRIMARY ? o : o->chain_parent;
  if (primary == NULL) {
    g_eax = SAB_DDERR_NOTFLIPPABLE;
    return;
  }
  struct sab_ddraw_surface* back = primary->own_back;
  if (back != NULL) {
    surface_sync_cpu(&back->pub);
    if (back->pub.width == primary->pub.width &&
        back->pub.height == primary->pub.height &&
        back->pub.format == primary->pub.format &&
        back->pub.pitch == primary->pub.pitch && back->pub.pixels != NULL &&
        primary->pub.pixels != NULL) {
      /* Real flips swap front and back buffers: the rendered image becomes
       * the front, and the back buffer keeps the previous front contents. */
      uint8_t* pixels = primary->pub.pixels;
      primary->pub.pixels = back->pub.pixels;
      back->pub.pixels = pixels;
      uint32_t va = primary->pixel_guest_va;
      primary->pixel_guest_va = back->pixel_guest_va;
      back->pixel_guest_va = va;
      primary->pub.sync = SAB_SYNC_CPU_NEWER;
      back->pub.sync = SAB_SYNC_CPU_NEWER;
    } else {
      uint32_t rows = primary->pub.height;
      uint32_t bytes = primary->pub.pitch * rows;
      if (back->pub.pitch == primary->pub.pitch && back->pub.height == rows)
        memcpy(primary->pub.pixels, back->pub.pixels, bytes);
      primary->pub.sync = SAB_SYNC_CPU_NEWER;
    }
  }
  sab_gfx_present_surface(&primary->pub);
  g_eax = SAB_DD_OK;
}

static void surf_GetAttachedSurface(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t caps_va = ARG(1), out = ARG(2);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (caps_va == 0 || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t caps = sab_rd32(caps_va);
  struct sab_ddraw_surface* found = NULL;
  if (caps & SAB_DDSCAPS_ZBUFFER) {
    if (o->pub.attached_z != NULL)
      found = iface_lookup(o->pub.attached_z->guest_iface);
    else if (o->chain_parent != NULL && o->chain_parent->pub.attached_z != NULL)
      found = iface_lookup(o->chain_parent->pub.attached_z->guest_iface);
  } else if (caps & SAB_DDSCAPS_BACKBUFFER) {
    if (o->pub.kind == SAB_SURF_PRIMARY) found = o->own_back;
  } else if (caps & SAB_DDSCAPS_FRONTBUFFER) {
    if (o->chain_parent != NULL) found = o->chain_parent;
  }
  if (found == NULL) {
    sab_wr32(out, 0);
    g_eax = SAB_DDERR_NOTFOUND;
    return;
  }
  surface_addref(found);
  sab_wr32(out, found->obj7);
  g_eax = SAB_DD_OK;
}

static void surf_GetBltStatus(void) {
  (void)ARG(1);
  g_eax = SAB_DD_OK;
}

static void surf_GetCaps(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t caps;
  surface_caps(o, &caps);
  sab_wr32(out, caps);
  sab_wr32(out + 4, 0);
  sab_wr32(out + 8, 0);
  sab_wr32(out + 12, 0);
  g_eax = SAB_DD_OK;
}

static void surf_GetClipper(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  sab_wr32(out, o->clipper_obj);
  g_eax = o->clipper_obj != 0 ? SAB_DD_OK : SAB_DDERR_NOCLIPPERATTACHED;
}

static void surf_GetColorKey(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t flags = ARG(1), out = ARG(2);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if ((flags & SAB_DDCKEY_SRCBLT) && o->pub.has_color_key) {
    sab_wr32(out, o->pub.color_key);
    sab_wr32(out + 4, o->pub.color_key);
    g_eax = SAB_DD_OK;
    return;
  }
  g_eax = SAB_DDERR_NOCOLORKEY;
}

static void surf_GetDC(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  surface_sync_cpu(&o->pub);
  if (o->dc_handle == 0) o->dc_handle = g_next_dc++;
  o->dc_refs += 1;
  sab_wr32(out, o->dc_handle);
  g_eax = SAB_DD_OK;
}

static void surf_GetFlipStatus(void) {
  (void)ARG(1);
  g_eax = SAB_DD_OK;
}

static void surf_GetOverlayPosition(void) {
  uint32_t px = ARG(1), py = ARG(2);
  if (px) sab_wr32(px, 0);
  if (py) sab_wr32(py, 0);
  sab_unimplemented("IDirectDrawSurface7::GetOverlayPosition");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_GetPalette(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  sab_wr32(out, o->palette_obj);
  g_eax = o->palette_obj != 0 ? SAB_DD_OK : SAB_DDERR(572);
}

static void surf_GetPixelFormat(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  struct sab_dd_pixelformat pf;
  surface_pixel_format(o, &pf);
  memcpy(SAB_G2H(out), &pf, sizeof(pf));
  g_eax = SAB_DD_OK;
}

static void surf_GetSurfaceDesc(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  struct sab_dd_surfacedesc2 d;
  surface_desc(o, &d);
  desc_write(out, &d);
  g_eax = SAB_DD_OK;
}

static void surf_Initialize(void) {
  g_eax = SAB_DDERR(5); /* DDERR_ALREADYINITIALIZED */
}

static void surf_IsLost(void) { g_eax = SAB_DD_OK; }

static void write_lock_desc(uint32_t out, struct sab_ddraw_surface* o,
                            uint32_t guest_ptr) {
  struct sab_dd_surfacedesc2 d;
  surface_desc(o, &d);
  d.dwFlags = SAB_DDSD_CAPS | SAB_DDSD_HEIGHT | SAB_DDSD_WIDTH | SAB_DDSD_PITCH |
              SAB_DDSD_PIXELFORMAT | SAB_DDSD_LPSURFACE;
  d.lpSurface = guest_ptr;
  desc_write(out, &d);
}

static void surf_Lock(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t rect_va = ARG(1), desc_va = ARG(2);
  if (o == NULL || desc_va == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  surface_sync_cpu(&o->pub);
  uint32_t bytes = sab_dd_pixel_bytes(o->pub.format);
  int32_t l = 0, t = 0, r = (int32_t)o->pub.width, b = (int32_t)o->pub.height;
  if (rect_va != 0) {
    l = (int32_t)sab_rd32(rect_va);
    t = (int32_t)sab_rd32(rect_va + 4);
    r = (int32_t)sab_rd32(rect_va + 8);
    b = (int32_t)sab_rd32(rect_va + 12);
    if (r <= l || b <= t) {
      g_eax = SAB_DDERR_INVALIDRECT;
      return;
    }
    clip_blt(&l, &t, &r, &b, o->pub.width, o->pub.height);
    if (r <= l || b <= t) {
      g_eax = SAB_DDERR_INVALIDRECT;
      return;
    }
  }
  uint32_t guest_ptr =
      SAB_H2G(o->pub.pixels + (size_t)t * o->pub.pitch + (size_t)l * bytes);
  write_lock_desc(desc_va, o, guest_ptr);
  g_eax = SAB_DD_OK;
}

static void surf_ReleaseDC(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t dc = ARG(1);
  if (o == NULL || dc == 0 || dc != o->dc_handle) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  if (o->dc_refs > 0) o->dc_refs -= 1;
  o->pub.sync = SAB_SYNC_CPU_NEWER;
  g_eax = SAB_DD_OK;
}

static void surf_Restore(void) { g_eax = SAB_DD_OK; }

static void surf_SetClipper(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t clipper = ARG(1);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (o->clipper_obj != 0 && sab_rd32(o->clipper_obj) != 0) {
    uint32_t* refs = (uint32_t*)SAB_G2H(o->clipper_obj + 4);
    if (*refs > 0) --*refs;
  }
  o->clipper_obj = clipper;
  if (clipper != 0) ++*(uint32_t*)SAB_G2H(clipper + 4);
  g_eax = SAB_DD_OK;
}

static void surf_SetColorKey(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t flags = ARG(1), ck_va = ARG(2);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if ((flags & SAB_DDCKEY_SRCBLT) == 0) {
    g_eax = SAB_DD_OK; /* destination keys are accepted but not used */
    return;
  }
  if (ck_va == 0) {
    o->pub.has_color_key = false;
    o->pub.color_key = 0;
    g_eax = SAB_DD_OK;
    return;
  }
  uint32_t key = sab_rd32(ck_va);
  o->pub.has_color_key = true;
  o->pub.color_key = key & (sab_dd_pixel_bytes(o->pub.format) == 1
                                ? 0xFFu
                                : sab_dd_pixel_bytes(o->pub.format) == 2 ? 0xFFFFu
                                                                         : 0xFFFFFFFFu);
  g_eax = SAB_DD_OK;
}

static void surf_SetOverlayPosition(void) {
  sab_unimplemented("IDirectDrawSurface7::SetOverlayPosition");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_SetPalette(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t pal = ARG(1);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (o->palette_obj != 0) {
    uint32_t* old_refs = (uint32_t*)SAB_G2H(o->palette_obj + 4);
    if (*old_refs > 0) --*old_refs;
  }
  o->palette_obj = pal;
  if (pal != 0) {
    sab_ddraw_palette_entries(pal, o->palette_argb, &o->has_palette);
    ++*(uint32_t*)SAB_G2H(pal + 4);
  } else {
    o->has_palette = false;
  }
  g_eax = SAB_DD_OK;
}

static void surf_Unlock(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  o->pub.sync = SAB_SYNC_CPU_NEWER;
  g_eax = SAB_DD_OK;
}

static void surf_UpdateOverlay(void) {
  sab_unimplemented("IDirectDrawSurface7::UpdateOverlay");
  g_eax = SAB_DDERR_UNSUPPORTED;
}
static void surf_UpdateOverlayDisplay(void) {
  sab_unimplemented("IDirectDrawSurface7::UpdateOverlayDisplay");
  g_eax = SAB_DDERR_UNSUPPORTED;
}
static void surf_UpdateOverlayZOrder(void) {
  sab_unimplemented("IDirectDrawSurface7::UpdateOverlayZOrder");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_GetDDInterface(void) {
  uint32_t out = ARG(1);
  if (out != 0) sab_wr32(out, 0);
  sab_unimplemented("IDirectDrawSurface7::GetDDInterface");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_PageLock(void) { g_eax = SAB_DD_OK; }
static void surf_PageUnlock(void) { g_eax = SAB_DD_OK; }

static void surf_SetSurfaceDesc(void) {
  sab_unimplemented("IDirectDrawSurface7::SetSurfaceDesc");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_SetPrivateData(void) {
  sab_unimplemented("IDirectDrawSurface7::SetPrivateData");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_GetPrivateData(void) {
  uint32_t size = ARG(3);
  if (size) sab_wr32(size, 0);
  sab_unimplemented("IDirectDrawSurface7::GetPrivateData");
  g_eax = SAB_DDERR_UNSUPPORTED;
}

static void surf_FreePrivateData(void) { g_eax = SAB_DD_OK; }

static void surf_GetUniquenessValue(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  g_eax = SAB_DD_OK;
}

static void surf_ChangeUniquenessValue(void) { g_eax = SAB_DD_OK; }

static void surf_SetPriority(void) { g_eax = SAB_DD_OK; }

static void surf_GetPriority(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  g_eax = SAB_DD_OK;
}

static void surf_SetLOD(void) { g_eax = SAB_DD_OK; }

static void surf_GetLOD(void) {
  uint32_t out = ARG(1);
  if (out) sab_wr32(out, 0);
  g_eax = SAB_DD_OK;
}

const struct sab_com_method sab_ddraw_surface7_methods[SAB_S7_METHOD_COUNT] = {
    [SAB_S7_QUERYINTERFACE] = {"IDirectDrawSurface7::QueryInterface",
                               surf_QueryInterface, 3 * 4},
    [SAB_S7_ADDREF] = {"IDirectDrawSurface7::AddRef", surf_AddRef, 4},
    [SAB_S7_RELEASE] = {"IDirectDrawSurface7::Release", surf_Release, 4},
    [SAB_S7_ADDATTACHEDSURFACE] = {"IDirectDrawSurface7::AddAttachedSurface",
                                   surf_AddAttachedSurface, 2 * 4},
    [SAB_S7_ADDOVERLAYDIRTYRECT] = {"IDirectDrawSurface7::AddOverlayDirtyRect",
                                    surf_AddOverlayDirtyRect, 2 * 4},
    [SAB_S7_BLT] = {"IDirectDrawSurface7::Blt", surf_Blt, 6 * 4},
    [SAB_S7_BLTBATCH] = {"IDirectDrawSurface7::BltBatch", surf_BltBatch, 4 * 4},
    [SAB_S7_BLTFAST] = {"IDirectDrawSurface7::BltFast", surf_BltFast, 6 * 4},
    [SAB_S7_DELETEATTACHEDSURFACE] = {"IDirectDrawSurface7::DeleteAttachedSurface",
                                      surf_DeleteAttachedSurface, 3 * 4},
    [SAB_S7_ENUMATTACHEDSURFACES] = {"IDirectDrawSurface7::EnumAttachedSurfaces",
                                     surf_EnumAttachedSurfaces, 3 * 4},
    [SAB_S7_ENUMOVERLAYZORDERS] = {"IDirectDrawSurface7::EnumOverlayZOrders",
                                   surf_EnumOverlayZOrders, 4 * 4},
    [SAB_S7_FLIP] = {"IDirectDrawSurface7::Flip", surf_Flip, 3 * 4},
    [SAB_S7_GETATTACHEDSURFACE] = {"IDirectDrawSurface7::GetAttachedSurface",
                                   surf_GetAttachedSurface, 3 * 4},
    [SAB_S7_GETBLTSTATUS] = {"IDirectDrawSurface7::GetBltStatus", surf_GetBltStatus,
                             2 * 4},
    [SAB_S7_GETCAPS] = {"IDirectDrawSurface7::GetCaps", surf_GetCaps, 2 * 4},
    [SAB_S7_GETCLIPPER] = {"IDirectDrawSurface7::GetClipper", surf_GetClipper, 2 * 4},
    [SAB_S7_GETCOLORKEY] = {"IDirectDrawSurface7::GetColorKey", surf_GetColorKey,
                            3 * 4},
    [SAB_S7_GETDC] = {"IDirectDrawSurface7::GetDC", surf_GetDC, 2 * 4},
    [SAB_S7_GETFLIPSTATUS] = {"IDirectDrawSurface7::GetFlipStatus", surf_GetFlipStatus,
                              2 * 4},
    [SAB_S7_GETOVERLAYPOSITION] = {"IDirectDrawSurface7::GetOverlayPosition",
                                   surf_GetOverlayPosition, 3 * 4},
    [SAB_S7_GETPALETTE] = {"IDirectDrawSurface7::GetPalette", surf_GetPalette, 2 * 4},
    [SAB_S7_GETPIXELFORMAT] = {"IDirectDrawSurface7::GetPixelFormat",
                               surf_GetPixelFormat, 2 * 4},
    [SAB_S7_GETSURFACEDESC] = {"IDirectDrawSurface7::GetSurfaceDesc",
                               surf_GetSurfaceDesc, 2 * 4},
    [SAB_S7_INITIALIZE] = {"IDirectDrawSurface7::Initialize", surf_Initialize, 3 * 4},
    [SAB_S7_ISLOST] = {"IDirectDrawSurface7::IsLost", surf_IsLost, 4},
    [SAB_S7_LOCK] = {"IDirectDrawSurface7::Lock", surf_Lock, 5 * 4},
    [SAB_S7_RELEASEDC] = {"IDirectDrawSurface7::ReleaseDC", surf_ReleaseDC, 2 * 4},
    [SAB_S7_RESTORE] = {"IDirectDrawSurface7::Restore", surf_Restore, 4},
    [SAB_S7_SETCLIPPER] = {"IDirectDrawSurface7::SetClipper", surf_SetClipper, 2 * 4},
    [SAB_S7_SETCOLORKEY] = {"IDirectDrawSurface7::SetColorKey", surf_SetColorKey,
                            3 * 4},
    [SAB_S7_SETOVERLAYPOSITION] = {"IDirectDrawSurface7::SetOverlayPosition",
                                   surf_SetOverlayPosition, 3 * 4},
    [SAB_S7_SETPALETTE] = {"IDirectDrawSurface7::SetPalette", surf_SetPalette, 2 * 4},
    [SAB_S7_UNLOCK] = {"IDirectDrawSurface7::Unlock", surf_Unlock, 2 * 4},
    [SAB_S7_UPDATEOVERLAY] = {"IDirectDrawSurface7::UpdateOverlay", surf_UpdateOverlay,
                              6 * 4},
    [SAB_S7_UPDATEOVERLAYDISPLAY] = {"IDirectDrawSurface7::UpdateOverlayDisplay",
                                     surf_UpdateOverlayDisplay, 2 * 4},
    [SAB_S7_UPDATEOVERLAYZORDER] = {"IDirectDrawSurface7::UpdateOverlayZOrder",
                                    surf_UpdateOverlayZOrder, 3 * 4},
    [SAB_S7_GETDDINTERFACE] = {"IDirectDrawSurface7::GetDDInterface",
                               surf_GetDDInterface, 2 * 4},
    [SAB_S7_PAGELOCK] = {"IDirectDrawSurface7::PageLock", surf_PageLock, 2 * 4},
    [SAB_S7_PAGEUNLOCK] = {"IDirectDrawSurface7::PageUnlock", surf_PageUnlock, 2 * 4},
    [SAB_S7_SETSURFACEDESC] = {"IDirectDrawSurface7::SetSurfaceDesc",
                               surf_SetSurfaceDesc, 3 * 4},
    [SAB_S7_SETPRIVATEDATA] = {"IDirectDrawSurface7::SetPrivateData",
                               surf_SetPrivateData, 5 * 4},
    [SAB_S7_GETPRIVATEDATA] = {"IDirectDrawSurface7::GetPrivateData",
                               surf_GetPrivateData, 4 * 4},
    [SAB_S7_FREEPRIVATEDATA] = {"IDirectDrawSurface7::FreePrivateData",
                                surf_FreePrivateData, 2 * 4},
    [SAB_S7_GETUNIQUENESSVALUE] = {"IDirectDrawSurface7::GetUniquenessValue",
                                   surf_GetUniquenessValue, 2 * 4},
    [SAB_S7_CHANGEUNIQUENESSVALUE] = {"IDirectDrawSurface7::ChangeUniquenessValue",
                                      surf_ChangeUniquenessValue, 4},
    [SAB_S7_SETPRIORITY] = {"IDirectDrawSurface7::SetPriority", surf_SetPriority, 2 * 4},
    [SAB_S7_GETPRIORITY] = {"IDirectDrawSurface7::GetPriority", surf_GetPriority, 2 * 4},
    [SAB_S7_SETLOD] = {"IDirectDrawSurface7::SetLOD", surf_SetLOD, 2 * 4},
    [SAB_S7_GETLOD] = {"IDirectDrawSurface7::GetLOD", surf_GetLOD, 2 * 4},
};

/* ── IDirectDrawSurface (version 1) aliases ───────────────────────────── */
static void surf1_GetCaps(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t caps;
  surface_caps(o, &caps);
  sab_wr32(out, caps);
  g_eax = SAB_DD_OK;
}

static void surf1_GetSurfaceDesc(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(1);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  struct sab_dd_surfacedesc2 d;
  surface_desc(o, &d);
  desc1_write(out, &d);
  g_eax = SAB_DD_OK;
}

static void surf1_Lock(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t rect_va = ARG(1), desc_va = ARG(2);
  if (o == NULL || desc_va == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  surface_sync_cpu(&o->pub);
  uint32_t bytes = sab_dd_pixel_bytes(o->pub.format);
  int32_t l = 0, t = 0, r = (int32_t)o->pub.width, b = (int32_t)o->pub.height;
  if (rect_va != 0) {
    l = (int32_t)sab_rd32(rect_va);
    t = (int32_t)sab_rd32(rect_va + 4);
    r = (int32_t)sab_rd32(rect_va + 8);
    b = (int32_t)sab_rd32(rect_va + 12);
    if (r <= l || b <= t) {
      g_eax = SAB_DDERR_INVALIDRECT;
      return;
    }
    clip_blt(&l, &t, &r, &b, o->pub.width, o->pub.height);
    if (r <= l || b <= t) {
      g_eax = SAB_DDERR_INVALIDRECT;
      return;
    }
  }
  uint32_t guest_ptr =
      SAB_H2G(o->pub.pixels + (size_t)t * o->pub.pitch + (size_t)l * bytes);
  struct sab_dd_surfacedesc2 d;
  surface_desc(o, &d);
  d.dwFlags = SAB_DDSD_CAPS | SAB_DDSD_HEIGHT | SAB_DDSD_WIDTH | SAB_DDSD_PITCH |
              SAB_DDSD_PIXELFORMAT | SAB_DDSD_LPSURFACE;
  d.lpSurface = guest_ptr;
  desc1_write(desc_va, &d);
  g_eax = SAB_DD_OK;
}

const struct sab_com_method sab_ddraw_surface1_methods[SAB_S1_METHOD_COUNT] = {
    [0] = {"IDirectDrawSurface::QueryInterface", surf_QueryInterface, 3 * 4},
    [1] = {"IDirectDrawSurface::AddRef", surf_AddRef, 4},
    [2] = {"IDirectDrawSurface::Release", surf_Release, 4},
    [3] = {"IDirectDrawSurface::AddAttachedSurface", surf_AddAttachedSurface, 2 * 4},
    [4] = {"IDirectDrawSurface::AddOverlayDirtyRect", surf_AddOverlayDirtyRect, 2 * 4},
    [5] = {"IDirectDrawSurface::Blt", surf_Blt, 6 * 4},
    [6] = {"IDirectDrawSurface::BltBatch", surf_BltBatch, 4 * 4},
    [7] = {"IDirectDrawSurface::BltFast", surf_BltFast, 6 * 4},
    [8] = {"IDirectDrawSurface::DeleteAttachedSurface", surf_DeleteAttachedSurface,
           3 * 4},
    [9] = {"IDirectDrawSurface::EnumAttachedSurfaces", surf_EnumAttachedSurfaces,
           3 * 4},
    [10] = {"IDirectDrawSurface::EnumOverlayZOrders", surf_EnumOverlayZOrders, 4 * 4},
    [11] = {"IDirectDrawSurface::Flip", surf_Flip, 3 * 4},
    [12] = {"IDirectDrawSurface::GetAttachedSurface", surf_GetAttachedSurface, 3 * 4},
    [13] = {"IDirectDrawSurface::GetBltStatus", surf_GetBltStatus, 2 * 4},
    [14] = {"IDirectDrawSurface::GetCaps", surf1_GetCaps, 2 * 4},
    [15] = {"IDirectDrawSurface::GetClipper", surf_GetClipper, 2 * 4},
    [16] = {"IDirectDrawSurface::GetColorKey", surf_GetColorKey, 3 * 4},
    [17] = {"IDirectDrawSurface::GetDC", surf_GetDC, 2 * 4},
    [18] = {"IDirectDrawSurface::GetFlipStatus", surf_GetFlipStatus, 2 * 4},
    [19] = {"IDirectDrawSurface::GetOverlayPosition", surf_GetOverlayPosition, 3 * 4},
    [20] = {"IDirectDrawSurface::GetPalette", surf_GetPalette, 2 * 4},
    [21] = {"IDirectDrawSurface::GetPixelFormat", surf_GetPixelFormat, 2 * 4},
    [22] = {"IDirectDrawSurface::GetSurfaceDesc", surf1_GetSurfaceDesc, 2 * 4},
    [23] = {"IDirectDrawSurface::Initialize", surf_Initialize, 3 * 4},
    [24] = {"IDirectDrawSurface::IsLost", surf_IsLost, 4},
    [25] = {"IDirectDrawSurface::Lock", surf1_Lock, 5 * 4},
    [26] = {"IDirectDrawSurface::ReleaseDC", surf_ReleaseDC, 2 * 4},
    [27] = {"IDirectDrawSurface::Restore", surf_Restore, 4},
    [28] = {"IDirectDrawSurface::SetClipper", surf_SetClipper, 2 * 4},
    [29] = {"IDirectDrawSurface::SetColorKey", surf_SetColorKey, 3 * 4},
    [30] = {"IDirectDrawSurface::SetOverlayPosition", surf_SetOverlayPosition, 3 * 4},
    [31] = {"IDirectDrawSurface::SetPalette", surf_SetPalette, 2 * 4},
    [32] = {"IDirectDrawSurface::Unlock", surf_Unlock, 2 * 4},
    [33] = {"IDirectDrawSurface::UpdateOverlay", surf_UpdateOverlay, 6 * 4},
    [34] = {"IDirectDrawSurface::UpdateOverlayDisplay", surf_UpdateOverlayDisplay,
            2 * 4},
    [35] = {"IDirectDrawSurface::UpdateOverlayZOrder", surf_UpdateOverlayZOrder, 3 * 4},
};

/* ── IDirect3DTexture2 alias ──────────────────────────────────────────── */
static void tex_QueryInterface(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t riid = ARG(1), out = ARG(2);
  if (o == NULL) {
    g_eax = SAB_DDERR_INVALIDOBJECT;
    return;
  }
  if (riid == 0 || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  uint32_t result = 0;
  if (sab_dd_iid_equal(riid, &SAB_IID_IUnknown) ||
      sab_dd_iid_equal(riid, &SAB_IID_IDirect3DTexture2)) {
    result = o->objtex;
  } else if (sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawSurface7)) {
    result = o->obj7;
  } else if (sab_dd_iid_equal(riid, &SAB_IID_IDirectDrawSurface)) {
    result = o->obj1;
  }
  if (result == 0) {
    sab_wr32(out, 0);
    g_eax = SAB_E_NOINTERFACE;
    return;
  }
  surface_addref(o);
  sab_wr32(out, result);
  g_eax = SAB_DD_OK;
}

static void tex_AddRef(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o) surface_addref(o);
  g_eax = o ? (uint32_t)o->refs : 0;
}

static void tex_Release(void) {
  struct sab_ddraw_surface* o = this_surface();
  if (o == NULL) {
    g_eax = 0;
    return;
  }
  int refs = o->refs;
  surface_release(o);
  g_eax = refs > 0 ? (uint32_t)(refs - 1) : 0;
}

static void tex_GetHandle(void) {
  struct sab_ddraw_surface* o = this_surface();
  uint32_t out = ARG(2);
  if (o == NULL || out == 0) {
    g_eax = SAB_DDERR_INVALIDPARAMS;
    return;
  }
  sab_wr32(out, o->obj7);
  g_eax = SAB_DD_OK;
}

static void tex_PaletteChanged(void) { g_eax = SAB_DD_OK; }
static void tex_Load(void) { g_eax = SAB_DD_OK; }

const struct sab_com_method sab_ddraw_texture2_methods[SAB_T2_METHOD_COUNT] = {
    [SAB_T2_QUERYINTERFACE] = {"IDirect3DTexture2::QueryInterface",
                               tex_QueryInterface, 3 * 4},
    [SAB_T2_ADDREF] = {"IDirect3DTexture2::AddRef", tex_AddRef, 4},
    [SAB_T2_RELEASE] = {"IDirect3DTexture2::Release", tex_Release, 4},
    [SAB_T2_GETHANDLE] = {"IDirect3DTexture2::GetHandle", tex_GetHandle, 3 * 4},
    [SAB_T2_PALETTECHANGED] = {"IDirect3DTexture2::PaletteChanged", tex_PaletteChanged,
                               3 * 4},
    [SAB_T2_LOAD] = {"IDirect3DTexture2::Load", tex_Load, 2 * 4},
};

/* ── GDI DC mapping ───────────────────────────────────────────────────── */
struct sab_surface* sab_surface_from_dc(uint32_t dc) {
  if (dc == 0) return NULL;
  for (struct sab_ddraw_surface* o = g_surfaces; o != NULL; o = o->next) {
    if (o->dc_handle == dc && !o->dead) return &o->pub;
  }
  return NULL;
}

uint32_t sab_ddraw_surface_from_dc(uint32_t dc, uint32_t out_va) {
  struct sab_surface* s = sab_surface_from_dc(dc);
  if (s == NULL) return SAB_DDERR(586); /* DDERR_NODC */
  if (out_va != 0) sab_wr32(out_va, s->guest_iface);
  return SAB_DD_OK;
}

void sab_ddraw_delete_all_surfaces(void) {
  while (g_surfaces != NULL) surface_destroy(g_surfaces);
  memset(g_iface_keys, 0, sizeof(g_iface_keys));
  memset(g_iface_values, 0, sizeof(g_iface_values));
  g_primary_va = 0;
}

/* ── Device surface enumeration ───────────────────────────────────────── */
uint32_t sab_ddraw_enum_surfaces(uint32_t flags, uint32_t filter_va, uint32_t ctx,
                                 uint32_t cb) {
  if (cb == 0) return SAB_DDERR_INVALIDPARAMS;
  uint32_t wanted_caps = 0, want_w = 0, want_h = 0;
  if (filter_va != 0) {
    uint32_t size = sab_rd32(filter_va);
    if (size >= sizeof(struct sab_dd_surfacedesc2)) {
      struct sab_dd_surfacedesc2 f;
      memcpy(&f, SAB_G2H(filter_va), sizeof(f));
      wanted_caps = f.ddsCaps.dwCaps;
      if (f.dwFlags & SAB_DDSD_WIDTH) want_w = f.dwWidth;
      if (f.dwFlags & SAB_DDSD_HEIGHT) want_h = f.dwHeight;
    }
  }
  bool match = (flags & 0x00000002u) != 0;   /* DDENUMSURFACES_MATCH */
  bool nomatch = (flags & 0x00000004u) != 0; /* DDENUMSURFACES_NOMATCH */
  uint32_t desc_va = sab_guest_alloc(sizeof(struct sab_dd_surfacedesc2), 4);
  if (desc_va == 0) return SAB_DDERR_OUTOFMEMORY;
  for (struct sab_ddraw_surface* o = g_surfaces; o != NULL; o = o->next) {
    if (o->dead) continue;
    if (want_w && o->pub.width != want_w) continue;
    if (want_h && o->pub.height != want_h) continue;
    bool caps_match = (o->pub.caps & wanted_caps) == wanted_caps;
    if (match && !caps_match) continue;
    if (nomatch && caps_match) continue;
    struct sab_dd_surfacedesc2 d;
    surface_desc(o, &d);
    memcpy(SAB_G2H(desc_va), &d, sizeof(d));
    uint32_t args[3] = {o->obj7, desc_va, ctx};
    if (sab_call_guest(cb, 3, args) == 0) break;
  }
  sab_guest_free(desc_va);
  return SAB_DD_OK;
}
