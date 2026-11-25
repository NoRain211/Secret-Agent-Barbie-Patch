/* GDI32: device contexts, bitmaps, DIB sections, fonts and text.
 * LoadImageA/DestroyIcon are USER32 exports but they create GDI objects, so
 * their bridges live here too. */
#include "win32.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sab_gdi.h"

#define SAB_IMAGE_BASE 0x00400000u
#define SAB_MAX_IMAGE_RESOURCE 0x04000000u

static struct gdi_dc g_dcs[SAB_MAX_DCS];
static struct gdi_bitmap g_bitmaps[SAB_MAX_BITMAPS];
static struct sab_icon g_icons[SAB_MAX_ICONS];
static uint32_t g_default_font;

/* ddraw provides the real definition; this keeps user32 linkable alone. */
__attribute__((weak)) struct sab_surface* sab_surface_from_dc(uint32_t dc) {
  (void)dc;
  return NULL;
}

__attribute__((weak)) void sab_surface_download(struct sab_surface* s) { (void)s; }

static struct gdi_dc* alloc_dc(void);

/* DirectDraw DCs are owned by ddraw, but the game still calls SelectObject,
 * SetTextColor and SetBkMode on them, so GDI state is kept in a stand-in DC
 * entry created on first use. The surface is re-resolved on every draw. */
static struct gdi_dc* ddraw_dc_from_handle(uint32_t hdc) {
  for (int i = 0; i < SAB_MAX_DCS; ++i) {
    if (g_dcs[i].used && g_dcs[i].ddraw_dc && g_dcs[i].handle == hdc) return &g_dcs[i];
  }
  if (!sab_surface_from_dc(hdc)) return NULL;
  struct gdi_dc* dc = alloc_dc();
  if (!dc) return NULL;
  dc->handle = hdc;
  dc->ddraw_dc = true;
  return dc;
}

/* ── Object lookup / creation ──────────────────────────────────────────── */
static struct gdi_dc* dc_from_handle(uint32_t hdc) {
  if (hdc >= HDC_DDRAW_FIRST && hdc <= HDC_DDRAW_LAST) return ddraw_dc_from_handle(hdc);
  if (hdc < HDC_FIRST || hdc >= HDC_FIRST + SAB_MAX_DCS) return NULL;
  struct gdi_dc* dc = &g_dcs[hdc - HDC_FIRST];
  return (dc->used && dc->handle == hdc && !dc->ddraw_dc) ? dc : NULL;
}

/* Fills the destination buffer of a DirectDraw DC; false if unsupported. */
static bool ddraw_text_target(uint32_t hdc, struct sab_gdi_text_params* p,
                              struct sab_surface** out) {
  struct sab_surface* s = sab_surface_from_dc(hdc);
  if (!s || !s->pixels) return false;
  switch (s->format) {
    case SAB_FMT_RGB565:
      p->format = SAB_GDI_FMT_16;
      p->red_mask = 0xF800; p->green_mask = 0x07E0; p->blue_mask = 0x001F;
      break;
    case SAB_FMT_XRGB1555:
    case SAB_FMT_ARGB1555:
      p->format = SAB_GDI_FMT_16;
      p->red_mask = 0x7C00; p->green_mask = 0x03E0; p->blue_mask = 0x001F;
      break;
    case SAB_FMT_XRGB8888:
    case SAB_FMT_ARGB8888:
      p->format = SAB_GDI_FMT_32;
      break;
    default:
      sab_unimplemented("GDI text on a DirectDraw surface of this pixel format");
      return false;
  }
  if (s->sync == SAB_SYNC_GPU_NEWER) sab_surface_download(s);
  p->pixels = s->pixels;
  p->pitch = s->pitch;
  p->width = (int)s->width;
  p->height = (int)s->height;
  p->top_down = true;
  *out = s;
  return true;
}

static struct gdi_bitmap* bitmap_from_handle(uint32_t h) {
  if (h < HBITMAP_FIRST || h >= HBITMAP_FIRST + SAB_MAX_BITMAPS) return NULL;
  struct gdi_bitmap* b = &g_bitmaps[h - HBITMAP_FIRST];
  return (b->used && b->handle == h) ? b : NULL;
}

static struct sab_icon* icon_from_handle(uint32_t h) {
  if (h < HICON_FIRST || h >= HICON_FIRST + SAB_MAX_ICONS) return NULL;
  struct sab_icon* i = &g_icons[h - HICON_FIRST];
  return (i->used && i->handle == h) ? i : NULL;
}

uint32_t sab_gdi_icon_alloc(bool is_cursor) {
  for (int i = 0; i < SAB_MAX_ICONS; ++i) {
    if (g_icons[i].used) continue;
    memset(&g_icons[i], 0, sizeof(g_icons[i]));
    g_icons[i].used = true;
    g_icons[i].handle = HICON_FIRST + (uint32_t)i;
    g_icons[i].is_cursor = is_cursor;
    return g_icons[i].handle;
  }
  return 0;
}

void sab_gdi_icon_free(uint32_t handle) {
  struct sab_icon* icon = icon_from_handle(handle);
  if (icon) icon->used = false;
}

static struct gdi_dc* alloc_dc(void) {
  for (int i = 0; i < SAB_MAX_DCS; ++i) {
    if (g_dcs[i].used) continue;
    memset(&g_dcs[i], 0, sizeof(g_dcs[i]));
    g_dcs[i].used = true;
    g_dcs[i].handle = HDC_FIRST + (uint32_t)i;
    g_dcs[i].text_color = 0x00000000;
    g_dcs[i].bk_color = 0x00FFFFFF;
    g_dcs[i].bk_mode = 2;
    return &g_dcs[i];
  }
  return NULL;
}

static struct gdi_bitmap* alloc_bitmap(void) {
  for (int i = 0; i < SAB_MAX_BITMAPS; ++i) {
    if (g_bitmaps[i].used) continue;
    memset(&g_bitmaps[i], 0, sizeof(g_bitmaps[i]));
    g_bitmaps[i].used = true;
    g_bitmaps[i].handle = HBITMAP_FIRST + (uint32_t)i;
    return &g_bitmaps[i];
  }
  return NULL;
}

uint32_t sab_gdi_create_window_dc(uint32_t hwnd) {
  struct gdi_dc* dc = alloc_dc();
  if (!dc) return 0;
  dc->window_dc = true;
  (void)hwnd;
  return dc->handle;
}

int sab_gdi_release_dc(uint32_t hdc) {
  struct gdi_dc* dc = dc_from_handle(hdc);
  if (!dc) return 1;
  dc->used = false;
  return 1;
}

static uint32_t ensure_default_font(void) {
  if (!g_default_font || !sab_gdi_font_valid(g_default_font)) {
    g_default_font = sab_gdi_font_create(-12, 400, false, false, false, "MS Sans Serif");
  }
  return g_default_font;
}

/* ── DIB helpers ───────────────────────────────────────────────────────── */
static uint32_t dib_pitch(int width, int bpp) {
  if (width <= 0) return 0;
  return (((uint32_t)width * (uint32_t)bpp + 31u) / 32u) * 4u;
}

static void default_masks(uint16_t bpp, uint32_t compression, uint32_t* masks) {
  if (bpp == 16) {
    if (compression == 3) { /* BI_BITFIELDS, filled by caller */
      return;
    }
    /* BI_RGB 16 bpp is X1R5G5B5 in Windows. */
    masks[0] = 0x7C00;
    masks[1] = 0x03E0;
    masks[2] = 0x001F;
  } else if (bpp == 32) {
    masks[0] = 0x00FF0000;
    masks[1] = 0x0000FF00;
    masks[2] = 0x000000FF;
  }
}

static int mask_shift(uint32_t m) {
  int s = 0;
  if (!m) return 0;
  while (!(m & 1)) {
    m >>= 1;
    ++s;
  }
  return s;
}

static int mask_bits(uint32_t m) {
  int n = 0;
  while (m) {
    n += (int)(m & 1u);
    m >>= 1;
  }
  return n;
}

static uint8_t extract_channel(uint32_t pixel, uint32_t mask) {
  int bits = mask_bits(mask);
  if (!bits) return 0;
  uint32_t max = (1u << bits) - 1u;
  uint32_t v = (pixel & mask) >> mask_shift(mask);
  return (uint8_t)((v * 255u + max / 2) / max);
}

/* Reads a DIB (BITMAPINFOHEADER + optional palette + pixels) from guest
 * memory and converts it into a 24-bpp bottom-up GDI bitmap. */
static uint32_t bitmap_from_dib(uint32_t dib_va, uint32_t dib_size, bool dib_section) {
  if (!dib_va || dib_size < sizeof(BITMAPINFOHEADER)) return 0;
  BITMAPINFOHEADER bi;
  memcpy(&bi, SAB_G2H(dib_va), sizeof(bi));
  if (bi.biSize < 40 || bi.biWidth <= 0 || bi.biHeight == 0) return 0;
  if (bi.biBitCount != 8 && bi.biBitCount != 16 && bi.biBitCount != 24 &&
      bi.biBitCount != 32) {
    return 0;
  }
  if (bi.biCompression != 0 && bi.biCompression != 3) return 0;

  int width = bi.biWidth;
  int height = bi.biHeight < 0 ? -bi.biHeight : bi.biHeight;
  bool top_down = bi.biHeight < 0;
  uint32_t masks[3] = {0, 0, 0};
  if (bi.biBitCount == 16 || bi.biBitCount == 32) {
    default_masks(bi.biBitCount, bi.biCompression, masks);
    if (bi.biCompression == 3) {
      if (dib_size < sizeof(BITMAPINFOHEADER) + 12) return 0;
      memcpy(masks, SAB_G2H(dib_va + sizeof(BITMAPINFOHEADER)), sizeof(masks));
    }
  }

  uint32_t palette_count = 0;
  if (bi.biBitCount == 8) {
    palette_count = bi.biClrUsed ? bi.biClrUsed : 256;
    if (palette_count > 256) palette_count = 256;
  }
  size_t header_size = bi.biSize >= 40 ? bi.biSize : sizeof(BITMAPINFOHEADER);
  if (bi.biCompression == 3 && bi.biSize == sizeof(BITMAPINFOHEADER)) header_size += 12;
  size_t palette_offset = header_size;
  size_t bits_offset = header_size + (size_t)palette_count * 4;
  if (bits_offset > dib_size) return 0;

  uint32_t src_pitch = dib_pitch(width, bi.biBitCount);
  if ((uint64_t)bits_offset + (uint64_t)src_pitch * (uint32_t)height > dib_size) {
    return 0;
  }
  uint32_t out_pitch = dib_pitch(width, 24);
  uint32_t out_size = out_pitch * (uint32_t)height;
  uint32_t bits_va = sab_guest_alloc(out_size, 16);
  if (!bits_va) return 0;

  const uint8_t* dib = (const uint8_t*)SAB_G2H(dib_va);
  const uint8_t* palette = dib + palette_offset;
  const uint8_t* src = dib + bits_offset;
  uint8_t* dst = (uint8_t*)SAB_G2H(bits_va);

  for (int y = 0; y < height; ++y) {
    int src_row = top_down ? height - 1 - y : y;
    int dst_row = y; /* GDI bitmaps are bottom-up */
    const uint8_t* sp = src + (size_t)src_row * src_pitch;
    uint8_t* dp = dst + (size_t)dst_row * out_pitch;
    for (int x = 0; x < width; ++x) {
      uint8_t r = 0, g = 0, b = 0;
      if (bi.biBitCount == 8) {
        uint8_t index = sp[x];
        if (index < palette_count) {
          const uint8_t* e = palette + (size_t)index * 4;
          b = e[0];
          g = e[1];
          r = e[2];
        }
      } else if (bi.biBitCount == 16) {
        uint16_t v;
        memcpy(&v, sp + (size_t)x * 2, 2);
        r = extract_channel(v, masks[0]);
        g = extract_channel(v, masks[1]);
        b = extract_channel(v, masks[2]);
      } else if (bi.biBitCount == 24) {
        b = sp[(size_t)x * 3 + 0];
        g = sp[(size_t)x * 3 + 1];
        r = sp[(size_t)x * 3 + 2];
      } else {
        uint32_t v;
        memcpy(&v, sp + (size_t)x * 4, 4);
        r = extract_channel(v, masks[0]);
        g = extract_channel(v, masks[1]);
        b = extract_channel(v, masks[2]);
      }
      dp[(size_t)x * 3 + 0] = b;
      dp[(size_t)x * 3 + 1] = g;
      dp[(size_t)x * 3 + 2] = r;
    }
  }

  struct gdi_bitmap* bm = alloc_bitmap();
  if (!bm) {
    sab_guest_free(bits_va);
    return 0;
  }
  memset(&bm->hdr, 0, sizeof(bm->hdr));
  bm->hdr.biSize = sizeof(BITMAPINFOHEADER);
  bm->hdr.biWidth = width;
  bm->hdr.biHeight = height;
  bm->hdr.biPlanes = 1;
  bm->hdr.biBitCount = 24;
  bm->hdr.biCompression = 0;
  bm->hdr.biSizeImage = out_size;
  bm->pitch = out_pitch;
  bm->bits_va = bits_va;
  bm->bits_size = out_size;
  bm->owns_bits = true;
  bm->is_dib_section = dib_section;
  return bm->handle;
}

/* ── BMP file and PE resource loading ──────────────────────────────────── */
/* The game builds Windows paths (backslashes, optional drive). Try the path
 * as given, with separators normalised, without a drive prefix, and finally
 * as a bare file name in the current directory. */
static FILE* open_bmp_path(const char* path) {
  FILE* f = fopen(path, "rb");
  if (f) return f;
  char buf[1024];
  size_t n = strlen(path);
  if (n == 0 || n >= sizeof(buf)) return NULL;
  memcpy(buf, path, n + 1);
  for (size_t i = 0; i < n; ++i) {
    if (buf[i] == '\\') buf[i] = '/';
  }
  f = fopen(buf, "rb");
  if (f) return f;
  if (n > 2 && buf[1] == ':' && buf[2] == '/') {
    f = fopen(buf + 2, "rb");
    if (f) return f;
  }
  const char* base = strrchr(buf, '/');
  if (base && base[1]) f = fopen(base + 1, "rb");
  return f;
}

static uint32_t bitmap_from_bmp_file(const char* path, bool dib_section) {
  FILE* f = open_bmp_path(path);
  if (!f) {
    sab_log("gdi: LoadImageA could not open '%s'", path);
    return 0;
  }
  uint8_t header[14];
  if (fread(header, 1, sizeof(header), f) != sizeof(header) || header[0] != 'B' ||
      header[1] != 'M') {
    fclose(f);
    return 0;
  }
  uint32_t info_size = 0;
  if (fread(&info_size, 1, 4, f) != 4 || info_size < 40) {
    fclose(f);
    return 0;
  }
  if (fseek(f, 14, SEEK_SET) != 0) {
    fclose(f);
    return 0;
  }
  long file_size = 0;
  if (fseek(f, 0, SEEK_END) != 0 || (file_size = ftell(f)) <= 0 ||
      fseek(f, 14, SEEK_SET) != 0) {
    fclose(f);
    return 0;
  }
  uint32_t dib_size = (uint32_t)(file_size - 14);
  uint32_t dib_va = sab_guest_alloc(dib_size, 16);
  if (!dib_va) {
    fclose(f);
    return 0;
  }
  size_t got = fread(SAB_G2H(dib_va), 1, dib_size, f);
  fclose(f);
  if (got != dib_size) {
    sab_guest_free(dib_va);
    return 0;
  }
  uint32_t handle = bitmap_from_dib(dib_va, dib_size, dib_section);
  sab_guest_free(dib_va);
  return handle;
}

static bool image_resource_dir(uint32_t* dir_rva, uint32_t* dir_size) {
  if (sab_rd16(SAB_IMAGE_BASE) != 0x5A4D) return false;
  uint32_t pe = sab_rd32(SAB_IMAGE_BASE + 0x3C);
  if (sab_rd32(SAB_IMAGE_BASE + pe) != 0x00004550u) return false;
  uint16_t magic = sab_rd16(SAB_IMAGE_BASE + pe + 24);
  if (magic != 0x10B) return false;
  uint32_t opt = SAB_IMAGE_BASE + pe + 24;
  /* Data directory index 2 is the resource table. */
  uint32_t rva = sab_rd32(opt + 96 + 2 * 8);
  uint32_t size = sab_rd32(opt + 96 + 2 * 8 + 4);
  if (!rva || !size || size > SAB_MAX_IMAGE_RESOURCE) return false;
  *dir_rva = rva;
  *dir_size = size;
  return true;
}

static uint32_t resource_dir_offset(uint32_t dir_rva, uint32_t offset) {
  uint32_t va = SAB_IMAGE_BASE + dir_rva + offset;
  return va;
}

static bool resource_name_matches(uint32_t dir_rva, uint32_t entry_va,
                                  const char* requested, uint32_t requested_id) {
  uint32_t name_or_id = sab_rd32(entry_va);
  if (name_or_id & 0x80000000u) {
    if (!requested) return false;
    uint32_t string_va = resource_dir_offset(dir_rva, name_or_id & 0x7FFFFFFFu);
    uint16_t len = sab_rd16(string_va);
    if (len > 128) return false;
    size_t n = strlen(requested);
    if (n != len) return false;
    for (uint16_t i = 0; i < len; ++i) {
      uint16_t c = sab_rd16(string_va + 2 + (uint32_t)i * 2);
      if (c > 0x7F) return false;
      char a = (char)c, b = requested[i];
      if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
      if (a != b) return false;
    }
    return true;
  }
  return requested_id != 0 && name_or_id == requested_id;
}

static uint32_t find_image_bitmap(uint32_t dir_rva, uint32_t dir_offset,
                                  const char* name, uint32_t id, int depth,
                                  uint32_t* out_size) {
  if (depth > 4) return 0;
  uint32_t o = resource_dir_offset(dir_rva, dir_offset);
  uint16_t named = sab_rd16(o + 12);
  uint16_t ids = sab_rd16(o + 14);
  uint32_t count = (uint32_t)named + ids;
  if (count > 4096) return 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t entry = o + 16 + i * 8;
    uint32_t name_or_id = sab_rd32(entry);
    uint32_t off = sab_rd32(entry + 4);
    bool is_dir = (off & 0x80000000u) != 0;
    uint32_t sub = off & 0x7FFFFFFFu;
    if (depth == 0) {
      /* Root: find RT_BITMAP (2). */
      if (!is_dir) continue;
      if (!(name_or_id & 0x80000000u) && name_or_id == 2) {
        uint32_t found = find_image_bitmap(dir_rva, sub, name, id, depth + 1, out_size);
        if (found) return found;
      }
    } else if (depth == 1) {
      if (!is_dir) continue;
      if (resource_name_matches(dir_rva, entry, name, id)) {
        uint32_t found = find_image_bitmap(dir_rva, sub, name, id, depth + 1, out_size);
        if (found) return found;
      }
    } else {
      if (is_dir) continue;
      /* First language entry wins. */
      uint32_t data_va = resource_dir_offset(dir_rva, sub);
      uint32_t data_rva = sab_rd32(data_va);
      uint32_t data_size = sab_rd32(data_va + 4);
      if (!data_rva || !data_size || data_size > SAB_MAX_IMAGE_RESOURCE) return 0;
      *out_size = data_size;
      return SAB_IMAGE_BASE + data_rva;
    }
  }
  return 0;
}

static uint32_t bitmap_from_image_resource(uint32_t name_va, bool dib_section) {
  uint32_t dir_rva, dir_size;
  if (!image_resource_dir(&dir_rva, &dir_size)) return 0;
  const char* name = NULL;
  uint32_t id = 0;
  char name_buf[128];
  if (name_va && name_va < 0x10000) {
    id = name_va;
  } else if (name_va) {
    const char* s = (const char*)SAB_G2H(name_va);
    size_t n = 0;
    while (s[n] && n + 1 < sizeof(name_buf)) {
      name_buf[n] = s[n];
      ++n;
    }
    name_buf[n] = '\0';
    if (n && name_buf[0] >= '0' && name_buf[0] <= '9') {
      id = (uint32_t)strtoul(name_buf, NULL, 10);
    } else {
      name = name_buf;
    }
  }
  uint32_t size = 0;
  uint32_t dib_va = find_image_bitmap(dir_rva, 0, name, id, 0, &size);
  if (!dib_va) return 0;
  return bitmap_from_dib(dib_va, size, dib_section);
}

/* ── GDI32 exports ─────────────────────────────────────────────────────── */
static void api_create_compatible_dc(void) {
  uint32_t source = ARG(0);
  struct gdi_dc* src = dc_from_handle(source);
  struct gdi_dc* dc = alloc_dc();
  if (!dc) {
    g_eax = 0;
    return;
  }
  if (src) {
    dc->text_color = src->text_color;
    dc->bk_color = src->bk_color;
    dc->bk_mode = src->bk_mode;
    dc->font = src->font;
  }
  g_eax = dc->handle;
}

static void api_delete_dc(void) { g_eax = (uint32_t)sab_gdi_release_dc(ARG(0)); }

static void api_select_object(void) {
  uint32_t hdc = ARG(0);
  uint32_t obj = ARG(1);
  struct gdi_dc* dc = dc_from_handle(hdc);
  if (!dc) {
    g_eax = 0;
    return;
  }
  struct gdi_bitmap* bm = bitmap_from_handle(obj);
  if (bm) {
    uint32_t old = dc->bitmap;
    dc->bitmap = obj;
    g_eax = old;
    return;
  }
  if (sab_gdi_font_valid(obj)) {
    uint32_t old = dc->font;
    dc->font = obj;
    g_eax = old;
    return;
  }
  /* Brushes, pens and regions are not used by the game. */
  g_eax = 0;
}

static void api_delete_object(void) {
  uint32_t obj = ARG(0);
  struct gdi_bitmap* bm = bitmap_from_handle(obj);
  if (bm) {
    if (bm->owns_bits && bm->bits_va) sab_guest_free(bm->bits_va);
    bm->used = false;
    for (int i = 0; i < SAB_MAX_DCS; ++i) {
      if (g_dcs[i].used && g_dcs[i].bitmap == obj) g_dcs[i].bitmap = 0;
    }
    g_eax = 1;
    return;
  }
  if (sab_gdi_font_valid(obj)) {
    sab_gdi_font_destroy(obj);
    for (int i = 0; i < SAB_MAX_DCS; ++i) {
      if (g_dcs[i].used && g_dcs[i].font == obj) g_dcs[i].font = 0;
    }
    g_eax = 1;
    return;
  }
  g_eax = 0;
}

static void fill_bitmap_struct(struct gdi_bitmap* bm, BITMAP* out) {
  memset(out, 0, sizeof(*out));
  out->bmType = 0;
  out->bmWidth = bm->hdr.biWidth;
  out->bmHeight = bm->hdr.biHeight;
  out->bmWidthBytes = (int32_t)bm->pitch;
  out->bmPlanes = bm->hdr.biPlanes ? bm->hdr.biPlanes : 1;
  out->bmBitsPixel = bm->hdr.biBitCount;
  out->bmBits = bm->bits_va;
}

static void api_get_object(void) {
  uint32_t handle = ARG(0);
  int cb = (int32_t)ARG(1);
  uint32_t out_va = ARG(2);
  if (!out_va || cb <= 0) {
    g_eax = 0;
    return;
  }
  uint8_t* out = (uint8_t*)SAB_G2H(out_va);
  struct gdi_bitmap* bm = bitmap_from_handle(handle);
  if (bm) {
    BITMAP bmp;
    fill_bitmap_struct(bm, &bmp);
    if (cb >= (int)sizeof(DIBSECTION) && bm->is_dib_section) {
      DIBSECTION ds;
      memset(&ds, 0, sizeof(ds));
      ds.dsBm = bmp;
      ds.dsBmih = bm->hdr;
      memcpy(ds.dsBitfields, bm->masks, sizeof(ds.dsBitfields));
      memcpy(out, &ds, sizeof(ds));
      g_eax = (uint32_t)sizeof(ds);
    } else {
      int n = cb < (int)sizeof(BITMAP) ? cb : (int)sizeof(BITMAP);
      memcpy(out, &bmp, (size_t)n);
      g_eax = (uint32_t)n;
    }
    return;
  }
  if (sab_gdi_font_valid(handle)) {
    LOGFONTA32 lf;
    if (cb < (int)sizeof(lf)) {
      g_eax = 0;
      return;
    }
    sab_gdi_font_logfont(handle, &lf);
    memcpy(out, &lf, sizeof(lf));
    g_eax = (uint32_t)sizeof(lf);
    return;
  }
  g_eax = 0;
}

static void api_get_device_caps(void) {
  uint32_t hdc = ARG(0);
  int index = (int32_t)ARG(1);
  (void)hdc;
  int value = 0;
  switch (index) {
    case 8: /* HORZRES */
    case 10: /* VERTRES */
      value = index == 8 ? 640 : 480;
      break;
    case 12: /* BITSPIXEL */
      value = 16;
      break;
    case 14: /* PLANES */
      value = 1;
      break;
    case 24: /* NUMCOLORS */
      value = -1;
      break;
    case 38: /* RASTERCAPS */
      value = 0x0001 | 0x0002 | 0x0004 | 0x0008 | 0x0010 | 0x0080;
      break;
    case 88: /* LOGPIXELSX */
    case 90: /* LOGPIXELSY */
      value = 96;
      break;
    case 34: /* TEXTCAPS */
      value = 0;
      break;
    case 104: /* SIZEPALETTE */
      value = 0;
      break;
    case 108: /* COLORRES */
      value = 24;
      break;
    case 110: /* PHYSICALWIDTH */
    case 112: /* PHYSICALHEIGHT */
      value = index == 110 ? 640 : 480;
      break;
    default:
      value = 0;
      break;
  }
  g_eax = (uint32_t)value;
}

static void api_create_dib_section(void) {
  uint32_t hdc = ARG(0);
  uint32_t pbmi_va = ARG(1);
  uint32_t usage = ARG(2);
  uint32_t ppv_va = ARG(3);
  uint32_t section = ARG(4);
  uint32_t offset = ARG(5);
  (void)hdc;
  (void)usage;
  (void)section;
  (void)offset;
  if (!pbmi_va) {
    g_eax = 0;
    return;
  }
  BITMAPINFOHEADER bi;
  memcpy(&bi, SAB_G2H(pbmi_va), sizeof(bi));
  if (bi.biSize < 40 || bi.biWidth <= 0 || bi.biHeight == 0 ||
      (bi.biBitCount != 16 && bi.biBitCount != 24 && bi.biBitCount != 32) ||
      (bi.biCompression != 0 && bi.biCompression != 3)) {
    g_eax = 0;
    return;
  }
  uint32_t masks[3] = {0, 0, 0};
  if (bi.biBitCount == 16 || bi.biBitCount == 32) {
    default_masks(bi.biBitCount, bi.biCompression, masks);
    if (bi.biCompression == 3) {
      memcpy(masks, SAB_G2H(pbmi_va + sizeof(BITMAPINFOHEADER)), sizeof(masks));
    }
  }
  int height = bi.biHeight < 0 ? -bi.biHeight : bi.biHeight;
  uint32_t pitch = dib_pitch(bi.biWidth, bi.biBitCount);
  uint64_t size64 = (uint64_t)pitch * (uint32_t)height;
  if (!pitch || size64 > 0x40000000u) {
    g_eax = 0;
    return;
  }
  uint32_t bits_va = sab_guest_alloc((uint32_t)size64, 16);
  if (!bits_va) {
    g_eax = 0;
    return;
  }
  struct gdi_bitmap* bm = alloc_bitmap();
  if (!bm) {
    sab_guest_free(bits_va);
    g_eax = 0;
    return;
  }
  bm->hdr = bi;
  bm->hdr.biSizeImage = (uint32_t)size64;
  memcpy(bm->masks, masks, sizeof(masks));
  bm->bits_va = bits_va;
  bm->bits_size = (uint32_t)size64;
  bm->pitch = pitch;
  bm->is_dib_section = true;
  bm->owns_bits = true;
  if (ppv_va) sab_wr32(ppv_va, bits_va);
  g_eax = bm->handle;
}

static void api_create_font(void) {
  int height = (int32_t)ARG(0);
  int width = (int32_t)ARG(1);
  int weight = (int32_t)ARG(4);
  bool italic = ARG(5) != 0;
  bool underline = ARG(6) != 0;
  bool strikeout = ARG(7) != 0;
  const char* face = (const char*)SAB_PTR(ARG(13));
  (void)width;
  char face_buf[32];
  face_buf[0] = '\0';
  if (face) {
    size_t n = strlen(face);
    if (n > 31) n = 31;
    memcpy(face_buf, face, n);
    face_buf[n] = '\0';
  }
  g_eax = sab_gdi_font_create(height, weight, italic, underline, strikeout, face_buf);
}

static void api_set_text_color(void) {
  struct gdi_dc* dc = dc_from_handle(ARG(0));
  if (!dc) {
    g_eax = 0xFFFFFFFFu;
    return;
  }
  uint32_t old = dc->text_color;
  dc->text_color = ARG(1);
  g_eax = old;
}

static void api_set_bk_color(void) {
  struct gdi_dc* dc = dc_from_handle(ARG(0));
  if (!dc) {
    g_eax = 0xFFFFFFFFu;
    return;
  }
  uint32_t old = dc->bk_color;
  dc->bk_color = ARG(1);
  g_eax = old;
}

static void api_set_bk_mode(void) {
  struct gdi_dc* dc = dc_from_handle(ARG(0));
  if (!dc) {
    g_eax = 0;
    return;
  }
  int old = dc->bk_mode;
  dc->bk_mode = (int32_t)ARG(1);
  g_eax = (uint32_t)old;
}

static void api_text_out(void) {
  uint32_t hdc = ARG(0);
  int x = (int32_t)ARG(1);
  int y = (int32_t)ARG(2);
  uint32_t text_va = ARG(3);
  int count = (int32_t)ARG(4);
  struct gdi_dc* dc = dc_from_handle(hdc);
  if (!dc || !text_va || count <= 0) {
    g_eax = 1;
    return;
  }
  uint32_t font = dc->font ? dc->font : ensure_default_font();
  struct sab_gdi_text_params p;
  memset(&p, 0, sizeof(p));
  if (dc->ddraw_dc) {
    struct sab_surface* surface = NULL;
    if (!ddraw_text_target(hdc, &p, &surface)) {
      g_eax = 1;
      return;
    }
    p.x = x;
    p.y = y;
    p.text = (const uint16_t*)SAB_G2H(text_va);
    p.length = count;
    p.color = dc->text_color;
    p.bk_mode = dc->bk_mode;
    p.bk_color = dc->bk_color;
    g_eax = sab_gdi_text_out(font, &p) ? 1 : 0;
    surface->sync = SAB_SYNC_CPU_NEWER;
    return;
  }
  struct gdi_bitmap* bm = bitmap_from_handle(dc->bitmap);
  if (!bm) {
    g_eax = 1;
    return;
  }
  int height = bm->hdr.biHeight < 0 ? -bm->hdr.biHeight : bm->hdr.biHeight;
  p.pixels = SAB_G2H(bm->bits_va);
  p.pitch = bm->pitch;
  p.width = bm->hdr.biWidth;
  p.height = height;
  p.format = bm->hdr.biBitCount;
  p.top_down = bm->hdr.biHeight < 0;
  p.red_mask = bm->masks[0];
  p.green_mask = bm->masks[1];
  p.blue_mask = bm->masks[2];
  p.x = x;
  p.y = y;
  p.text = (const uint16_t*)SAB_G2H(text_va);
  p.length = count;
  p.color = dc->text_color;
  p.bk_mode = dc->bk_mode;
  p.bk_color = dc->bk_color;
  g_eax = sab_gdi_text_out(font, &p) ? 1 : 0;
}

static void api_get_text_extent(void) {
  uint32_t hdc = ARG(0);
  uint32_t text_va = ARG(1);
  int count = (int32_t)ARG(2);
  uint32_t size_va = ARG(3);
  struct gdi_dc* dc = dc_from_handle(hdc);
  if (!dc || !text_va || !size_va) {
    g_eax = 0;
    return;
  }
  uint32_t font = dc->font ? dc->font : ensure_default_font();
  int width = 0, height = 0;
  if (!sab_gdi_text_extent(font, (const uint16_t*)SAB_G2H(text_va), count, &width,
                           &height)) {
    g_eax = 0;
    return;
  }
  SIZE32 size = {width, height};
  memcpy(SAB_G2H(size_va), &size, sizeof(size));
  g_eax = 1;
}

static void api_gdi_flush(void) { g_eax = 1; }

/* ── USER32 LoadImageA / DestroyIcon ───────────────────────────────────── */
static void api_load_image(void) {
  uint32_t instance = ARG(0);
  uint32_t name_va = ARG(1);
  uint32_t type = ARG(2);
  uint32_t cx = ARG(3);
  uint32_t cy = ARG(4);
  uint32_t flags = ARG(5);
  (void)instance;
  (void)cx;
  (void)cy;

  if (type == IMAGE_BITMAP) {
    if (flags & LR_LOADFROMFILE) {
      if (!name_va) {
        g_eax = 0;
        return;
      }
      g_eax = bitmap_from_bmp_file((const char*)SAB_G2H(name_va),
                                   (flags & LR_CREATEDIBSECTION) != 0);
    } else {
      g_eax = bitmap_from_image_resource(name_va,
                                         (flags & LR_CREATEDIBSECTION) != 0);
    }
    return;
  }
  /* Icons and cursors are not rendered by this port: the game draws its own
   * cursor and the window icon is managed by the host window. */
  g_eax = sab_gdi_icon_alloc(type == IMAGE_CURSOR);
}

static void api_destroy_icon(void) {
  sab_gdi_icon_free(ARG(0));
  g_eax = 1;
}

const struct sab_export g_sab_user32_gdi_exports[] = {
    {"GDI32.DLL", "CreateCompatibleDC", 0, api_create_compatible_dc, 4},
    {"GDI32.DLL", "DeleteDC", 0, api_delete_dc, 4},
    {"GDI32.DLL", "SelectObject", 0, api_select_object, 8},
    {"GDI32.DLL", "DeleteObject", 0, api_delete_object, 4},
    {"GDI32.DLL", "GetObjectA", 0, api_get_object, 12},
    {"GDI32.DLL", "GetDeviceCaps", 0, api_get_device_caps, 8},
    {"GDI32.DLL", "CreateDIBSection", 0, api_create_dib_section, 24},
    {"GDI32.DLL", "CreateFontA", 0, api_create_font, 56},
    {"GDI32.DLL", "SetTextColor", 0, api_set_text_color, 8},
    {"GDI32.DLL", "SetBkColor", 0, api_set_bk_color, 8},
    {"GDI32.DLL", "SetBkMode", 0, api_set_bk_mode, 8},
    {"GDI32.DLL", "TextOutW", 0, api_text_out, 20},
    {"GDI32.DLL", "GetTextExtentPoint32W", 0, api_get_text_extent, 16},
    {"GDI32.DLL", "GdiFlush", 0, api_gdi_flush, 0},
    {"USER32.DLL", "LoadImageA", 0, api_load_image, 24},
    {"USER32.DLL", "DestroyIcon", 0, api_destroy_icon, 4},
};
const size_t g_sab_user32_gdi_export_count =
    sizeof(g_sab_user32_gdi_exports) / sizeof(g_sab_user32_gdi_exports[0]);
