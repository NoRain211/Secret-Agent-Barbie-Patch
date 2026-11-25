/* USER32: window classes, the SDL window, window procedures and the
 * non-queue window APIs. The message queue and input translation live in
 * queue.c; GDI32 lives in gdi.c / gdi_text.c. */
#include "win32.h"

#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include "sab_gdi.h"

SDL_Window* g_sab_sdl_window;
uint32_t g_sab_main_hwnd;

static struct sab_wndclass g_classes[SAB_MAX_CLASSES];
static struct sab_window g_windows[SAB_MAX_WINDOWS];

#define SAB_LOGICAL_WIDTH 640
#define SAB_LOGICAL_HEIGHT 480

/* ── Small helpers ─────────────────────────────────────────────────────── */
static const char* guest_string(uint32_t va) { return va ? (const char*)SAB_G2H(va) : ""; }

static void copy_guest_string(char* dst, size_t cap, uint32_t va) {
  if (!cap) return;
  dst[0] = '\0';
  if (!va) return;
  const char* src = (const char*)SAB_G2H(va);
  size_t n = 0;
  while (n + 1 < cap && src[n]) {
    dst[n] = src[n];
    ++n;
  }
  dst[n] = '\0';
}

/* ── Code page helpers ─────────────────────────────────────────────────── */
static const uint16_t g_cp1252_high[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
};

static size_t utf8_put(char* dst, size_t cap, size_t pos, uint32_t cp) {
  char tmp[4];
  size_t n;
  if (cp < 0x80) {
    tmp[0] = (char)cp;
    n = 1;
  } else if (cp < 0x800) {
    tmp[0] = (char)(0xC0 | (cp >> 6));
    tmp[1] = (char)(0x80 | (cp & 0x3F));
    n = 2;
  } else if (cp < 0x10000) {
    tmp[0] = (char)(0xE0 | (cp >> 12));
    tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    tmp[2] = (char)(0x80 | (cp & 0x3F));
    n = 3;
  } else {
    tmp[0] = (char)(0xF0 | (cp >> 18));
    tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    tmp[3] = (char)(0x80 | (cp & 0x3F));
    n = 4;
  }
  if (pos + n < cap) {
    memcpy(dst + pos, tmp, n);
    return pos + n;
  }
  return pos;
}

int sab_cp1252_to_utf8(const char* src, char* dst, size_t cap) {
  size_t out = 0;
  if (!cap) return 0;
  for (size_t i = 0; src && src[i]; ++i) {
    uint8_t b = (uint8_t)src[i];
    uint32_t cp = (b >= 0x80 && b < 0xA0) ? g_cp1252_high[b - 0x80] : b;
    out = utf8_put(dst, cap, out, cp);
  }
  dst[out < cap ? out : cap - 1] = '\0';
  return (int)out;
}

void sab_utf16_to_utf8(const uint16_t* src, int len, char* dst, size_t cap) {
  size_t out = 0;
  if (!cap) return;
  for (int i = 0; i < len && src[i]; ++i) {
    uint32_t cp = src[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < len && src[i + 1] >= 0xDC00 &&
        src[i + 1] <= 0xDFFF) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (src[i + 1] - 0xDC00);
      ++i;
    }
    out = utf8_put(dst, cap, out, cp);
  }
  dst[out < cap ? out : cap - 1] = '\0';
}

/* ── Class and window tables ───────────────────────────────────────────── */
struct sab_wndclass* sab_class_from_name(const char* name) {
  if (!name) return NULL;
  for (int i = 0; i < SAB_MAX_CLASSES; ++i) {
    if (g_classes[i].used && strcasecmp(g_classes[i].name, name) == 0) return &g_classes[i];
  }
  return NULL;
}

struct sab_wndclass* sab_class_from_atom(uint32_t atom) {
  for (int i = 0; i < SAB_MAX_CLASSES; ++i) {
    if (g_classes[i].used && g_classes[i].atom == atom) return &g_classes[i];
  }
  return NULL;
}

struct sab_window* sab_window_from_hwnd(uint32_t hwnd) {
  if (hwnd < HWND_FIRST) return NULL;
  uint32_t index = hwnd - HWND_FIRST;
  if (index >= SAB_MAX_WINDOWS) return NULL;
  if (!g_windows[index].used || g_windows[index].hwnd != hwnd) return NULL;
  return &g_windows[index];
}

static struct sab_window* alloc_window(void) {
  for (int i = 0; i < SAB_MAX_WINDOWS; ++i) {
    if (!g_windows[i].used) {
      memset(&g_windows[i], 0, sizeof(g_windows[i]));
      g_windows[i].used = true;
      g_windows[i].hwnd = HWND_FIRST + (uint32_t)i;
      return &g_windows[i];
    }
  }
  return NULL;
}

void sab_window_client_size(const struct sab_window* w, int* cw, int* ch) {
  if (!w) {
    *cw = SAB_LOGICAL_WIDTH;
    *ch = SAB_LOGICAL_HEIGHT;
    return;
  }
  if (w->is_main) {
    *cw = SAB_LOGICAL_WIDTH;
    *ch = SAB_LOGICAL_HEIGHT;
  } else {
    *cw = w->width > 0 ? w->width : SAB_LOGICAL_WIDTH;
    *ch = w->height > 0 ? w->height : SAB_LOGICAL_HEIGHT;
  }
}

void sab_main_window_pixel_size(int* pw, int* ph) {
  *pw = SAB_LOGICAL_WIDTH;
  *ph = SAB_LOGICAL_HEIGHT;
  if (g_sab_sdl_window) {
    int w = 0, h = 0;
    SDL_GetWindowSize(g_sab_sdl_window, &w, &h);
    if (w > 0 && h > 0) {
      *pw = w;
      *ph = h;
    }
  }
}

void sab_logical_to_window(float lx, float ly, float* wx, float* wy) {
  int pw, ph;
  sab_main_window_pixel_size(&pw, &ph);
  *wx = lx * (float)pw / (float)SAB_LOGICAL_WIDTH;
  *wy = ly * (float)ph / (float)SAB_LOGICAL_HEIGHT;
}

void sab_window_to_logical(float wx, float wy, int* lx, int* ly) {
  int pw, ph;
  sab_main_window_pixel_size(&pw, &ph);
  int x = (int)(wx * (float)SAB_LOGICAL_WIDTH / (float)pw);
  int y = (int)(wy * (float)SAB_LOGICAL_HEIGHT / (float)ph);
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x >= SAB_LOGICAL_WIDTH) x = SAB_LOGICAL_WIDTH - 1;
  if (y >= SAB_LOGICAL_HEIGHT) y = SAB_LOGICAL_HEIGHT - 1;
  *lx = x;
  *ly = y;
}

/* ── SDL window creation ───────────────────────────────────────────────── */
static bool ensure_sdl_video(void) {
  if (SDL_WasInit(SDL_INIT_VIDEO)) return true;
  return SDL_InitSubSystem(SDL_INIT_VIDEO);
}

static SDL_Window* create_sdl_main_window(const char* title, bool visible) {
  if (!ensure_sdl_video()) {
    sab_log("user32: SDL video init failed: %s", SDL_GetError());
    return NULL;
  }
  char utf8[512];
  sab_cp1252_to_utf8(title && *title ? title : "Secret Agent Barbie", utf8, sizeof(utf8));

  int scale = 1;
  SDL_Rect usable = {0, 0, 640, 480};
  SDL_DisplayID display = SDL_GetPrimaryDisplay();
  if (display && SDL_GetDisplayUsableBounds(display, &usable)) {
    if (usable.w >= SAB_LOGICAL_WIDTH * 2 && usable.h >= SAB_LOGICAL_HEIGHT * 2) scale = 2;
  }
  int ww = SAB_LOGICAL_WIDTH * scale;
  int wh = SAB_LOGICAL_HEIGHT * scale;

  SDL_Window* win = SDL_CreateWindow(utf8, ww, wh,
                                     SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
  if (!win) {
    /* The dummy video driver in tests has no OpenGL; ddraw is not part of
     * such a build, so retry without the flag. */
    win = SDL_CreateWindow(utf8, ww, wh, SDL_WINDOW_RESIZABLE);
  }
  if (!win) {
    sab_log("user32: SDL_CreateWindow failed: %s", SDL_GetError());
    return NULL;
  }
  if (display) SDL_SetWindowPosition(win, usable.x + (usable.w - ww) / 2,
                                     usable.y + (usable.h - wh) / 2);
  if (!visible) SDL_HideWindow(win);
  return win;
}

/* ── Message sending ───────────────────────────────────────────────────── */
static uint32_t destroy_window(uint32_t hwnd);

uint32_t sab_def_window_proc(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam) {
  struct sab_window* w = sab_window_from_hwnd(hwnd);
  switch (msg) {
    case WM_NCCREATE:
      return 1;
    case WM_CREATE:
      return 0;
    case WM_CLOSE:
      destroy_window(hwnd);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_NCHITTEST:
      return HTCLIENT;
    case WM_MOUSEACTIVATE:
      return MA_ACTIVATE;
    case WM_SETCURSOR:
      return 1;
    case WM_GETDLGCODE:
      return 0;
    case WM_GETTEXT:
      if (w && wparam && lparam) {
        size_t cap = wparam;
        size_t n = strlen(w->title);
        if (n >= cap) n = cap ? cap - 1 : 0;
        memcpy(SAB_G2H(lparam), w->title, n);
        ((char*)SAB_G2H(lparam))[n] = '\0';
        return (uint32_t)n;
      }
      return 0;
    case WM_GETTEXTLENGTH:
      return w ? (uint32_t)strlen(w->title) : 0;
    case WM_SETTEXT:
      if (w && lparam) {
        copy_guest_string(w->title, sizeof(w->title), lparam);
        if (w->is_main && g_sab_sdl_window) {
          char utf8[512];
          sab_cp1252_to_utf8(w->title, utf8, sizeof(utf8));
          SDL_SetWindowTitle(g_sab_sdl_window, utf8);
        }
      }
      return 1;
    case WM_SETICON:
    case WM_GETICON:
      return 0;
    case WM_SYSCOMMAND: {
      uint32_t cmd = wparam & 0xFFF0;
      if (cmd == 0xF060) { /* SC_CLOSE */
        sab_send_message(hwnd, WM_CLOSE, 0, 0);
      } else if (cmd == 0xF020) { /* SC_MINIMIZE */
        if (w && w->is_main && g_sab_sdl_window) SDL_MinimizeWindow(g_sab_sdl_window);
      } else if (cmd == 0xF030) { /* SC_MAXIMIZE */
        if (w && w->is_main && g_sab_sdl_window) SDL_MaximizeWindow(g_sab_sdl_window);
      } else if (cmd == 0xF120) { /* SC_RESTORE */
        if (w && w->is_main && g_sab_sdl_window) SDL_RestoreWindow(g_sab_sdl_window);
      }
      return 0;
    }
    case WM_QUERYDRAGICON:
    case WM_QUERYENDSESSION:
    case WM_ENDSESSION:
    case WM_ACTIVATE:
    case WM_ACTIVATEAPP:
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
    case WM_SHOWWINDOW:
    case WM_WINDOWPOSCHANGED:
    case WM_NCACTIVATE:
    case WM_NCPAINT:
    case WM_SYNCPAINT:
    case WM_PAINT:
    case WM_NCDESTROY:
    case WM_DESTROY:
    default:
      return 0;
  }
}

uint32_t sab_send_message(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam) {
  if (!hwnd || hwnd == HWND_DESKTOP) return sab_def_window_proc(hwnd, msg, wparam, lparam);
  struct sab_window* w = sab_window_from_hwnd(hwnd);
  if (!w) return 0;
  if (!w->wndproc) return sab_def_window_proc(hwnd, msg, wparam, lparam);
  if (msg == WM_SETTEXT) {
    /* Keep host window state in sync even if the guest proc ignores it. */
    sab_def_window_proc(hwnd, msg, wparam, lparam);
  }
  uint32_t args[4] = {hwnd, msg, wparam, lparam};
  return sab_call_guest(w->wndproc, 4, args);
}

/* ── Message-sequence helpers used by CreateWindowExA ──────────────────── */
static void fill_create_struct(uint32_t va, const struct sab_window* w, int cx, int cy,
                               int x, int y, uint32_t hmenu, uint32_t name_va,
                               uint32_t class_va) {
  CREATESTRUCTA cs;
  memset(&cs, 0, sizeof(cs));
  cs.lpCreateParams = w->create_param;
  cs.hInstance = w->inst;
  cs.hMenu = hmenu;
  cs.hwndParent = w->parent;
  cs.cy = cy;
  cs.cx = cx;
  cs.y = y;
  cs.x = x;
  cs.style = w->style;
  cs.lpszName = name_va;
  cs.lpszClass = class_va;
  cs.dwExStyle = w->exstyle;
  memcpy(SAB_G2H(va), &cs, sizeof(cs));
}

/* ── USER32 exports ────────────────────────────────────────────────────── */
static void api_register_class_ex(void) {
  uint32_t va = ARG(0);
  WNDCLASSEXA cls;
  memset(&cls, 0, sizeof(cls));
  if (!va) {
    g_eax = 0;
    return;
  }
  memcpy(&cls, SAB_G2H(va), sizeof(cls));
  if (!cls.cbSize || cls.cbSize < 48) sab_log("user32: WNDCLASSEXA cbSize %u", cls.cbSize);
  if (!cls.lpfnWndProc || !cls.lpszClassName) {
    g_eax = 0;
    return;
  }
  char name[128];
  copy_guest_string(name, sizeof(name), cls.lpszClassName);
  if (!name[0] || sab_class_from_name(name)) {
    g_eax = 0;
    return;
  }
  for (int i = 0; i < SAB_MAX_CLASSES; ++i) {
    if (g_classes[i].used) continue;
    memset(&g_classes[i], 0, sizeof(g_classes[i]));
    g_classes[i].used = true;
    g_classes[i].atom = 0xC000u + (uint32_t)i;
    memcpy(g_classes[i].name, name, sizeof(name));
    g_classes[i].wndproc = cls.lpfnWndProc;
    g_classes[i].hinstance = cls.hInstance;
    g_classes[i].style = cls.style;
    g_classes[i].icon = cls.hIcon;
    g_classes[i].cursor = cls.hCursor;
    g_classes[i].background = cls.hbrBackground;
    g_classes[i].cls_extra = cls.cbClsExtra;
    g_classes[i].wnd_extra = cls.cbWndExtra;
    g_eax = g_classes[i].atom;
    return;
  }
  g_eax = 0;
}

static void api_unregister_class(void) {
  uint32_t name_or_atom = ARG(0);
  struct sab_wndclass* cls = NULL;
  if (name_or_atom && name_or_atom < 0x10000) {
    cls = sab_class_from_atom(name_or_atom);
  } else {
    cls = sab_class_from_name(guest_string(name_or_atom));
  }
  if (!cls) {
    g_eax = 0;
    return;
  }
  cls->used = false;
  g_eax = 1;
}

static void api_create_window_ex(void) {
  uint32_t exstyle = ARG(0);
  uint32_t class_name_va = ARG(1);
  uint32_t window_name_va = ARG(2);
  uint32_t style = ARG(3);
  int x = (int32_t)ARG(4);
  int y = (int32_t)ARG(5);
  int cx = (int32_t)ARG(6);
  int cy = (int32_t)ARG(7);
  uint32_t parent = ARG(8);
  uint32_t menu = ARG(9);
  uint32_t inst = ARG(10);
  uint32_t param = ARG(11);

  struct sab_wndclass* cls = NULL;
  if (class_name_va && class_name_va < 0x10000) {
    cls = sab_class_from_atom(class_name_va);
  } else {
    cls = sab_class_from_name(guest_string(class_name_va));
  }
  if (!cls) {
    sab_log("user32: CreateWindowExA with unregistered class '%s'",
            class_name_va < 0x10000 ? "<atom>" : guest_string(class_name_va));
    g_eax = 0;
    return;
  }

  struct sab_window* w = alloc_window();
  if (!w) {
    g_eax = 0;
    return;
  }
  w->class_atom = cls->atom;
  w->wndproc = cls->wndproc;
  w->parent = parent;
  w->inst = inst;
  w->create_param = param;
  w->style = style;
  w->exstyle = exstyle;
  memcpy(w->class_name, cls->name, sizeof(w->class_name));
  copy_guest_string(w->title, sizeof(w->title), window_name_va);
  w->x = x;
  w->y = y;

  bool is_child = (style & WS_CHILD) != 0;
  w->is_main = !is_child && g_sab_sdl_window == NULL;
  if (w->is_main) {
    w->width = SAB_LOGICAL_WIDTH;
    w->height = SAB_LOGICAL_HEIGHT;
    g_sab_sdl_window = create_sdl_main_window(w->title, (style & WS_VISIBLE) != 0);
    if (!g_sab_sdl_window) {
      w->used = false;
      g_eax = 0;
      return;
    }
    g_sab_main_hwnd = w->hwnd;
  } else {
    w->width = cx > 0 ? cx : SAB_LOGICAL_WIDTH;
    w->height = cy > 0 ? cy : SAB_LOGICAL_HEIGHT;
  }

  uint32_t cs_va = sab_guest_alloc(sizeof(CREATESTRUCTA), 4);
  fill_create_struct(cs_va, w, cx, cy, x, y, menu, window_name_va, class_name_va);

  uint32_t mmi_va = sab_guest_alloc(sizeof(MINMAXINFO), 4);
  MINMAXINFO mmi;
  memset(&mmi, 0, sizeof(mmi));
  mmi.ptMaxSize.x = SAB_LOGICAL_WIDTH;
  mmi.ptMaxSize.y = SAB_LOGICAL_HEIGHT;
  mmi.ptMinTrackSize.x = 112;
  mmi.ptMinTrackSize.y = 27;
  mmi.ptMaxTrackSize.x = SAB_LOGICAL_WIDTH;
  mmi.ptMaxTrackSize.y = SAB_LOGICAL_HEIGHT;
  memcpy(SAB_G2H(mmi_va), &mmi, sizeof(mmi));
  sab_send_message(w->hwnd, WM_GETMINMAXINFO, 0, mmi_va);

  uint32_t window_result = sab_send_message(w->hwnd, WM_NCCREATE, 1, cs_va);
  if (!window_result) {
    if (w->is_main) {
      SDL_DestroyWindow(g_sab_sdl_window);
      g_sab_sdl_window = NULL;
      g_sab_main_hwnd = 0;
    }
    w->used = false;
    g_eax = 0;
    return;
  }

  uint32_t rect_va = sab_guest_alloc(sizeof(RECT), 4);
  RECT rect = {0, 0, cx, cy};
  memcpy(SAB_G2H(rect_va), &rect, sizeof(rect));
  sab_send_message(w->hwnd, WM_NCCALCSIZE, 0, rect_va);

  int32_t create_result = (int32_t)sab_send_message(w->hwnd, WM_CREATE, 0, cs_va);
  if (create_result == -1) {
    destroy_window(w->hwnd);
    g_eax = 0;
    return;
  }
  w->visible = (style & WS_VISIBLE) != 0;
  g_eax = w->hwnd;
}

static uint32_t destroy_window(uint32_t hwnd) {
  struct sab_window* w = sab_window_from_hwnd(hwnd);
  if (!w) return hwnd == HWND_DESKTOP ? 0 : 1;
  sab_send_message(hwnd, WM_DESTROY, 0, 0);
  sab_send_message(hwnd, WM_NCDESTROY, 0, 0);
  if (w->is_main) {
    if (g_sab_sdl_window) SDL_DestroyWindow(g_sab_sdl_window);
    g_sab_sdl_window = NULL;
    g_sab_main_hwnd = 0;
    g_sab_focus_hwnd = 0;
  }
  w->used = false;
  return 1;
}

static void api_destroy_window(void) { g_eax = destroy_window(ARG(0)); }

static void api_def_window_proc(void) {
  g_eax = sab_def_window_proc(ARG(0), ARG(1), ARG(2), ARG(3));
}

static void api_send_message(void) {
  uint32_t hwnd = ARG(0);
  if (hwnd == 0xFFFF) { /* HWND_BROADCAST */
    for (int i = 0; i < SAB_MAX_WINDOWS; ++i) {
      if (g_windows[i].used) {
        sab_send_message(g_windows[i].hwnd, ARG(1), ARG(2), ARG(3));
      }
    }
    g_eax = 0;
    return;
  }
  g_eax = sab_send_message(hwnd, ARG(1), ARG(2), ARG(3));
}

static void api_show_window(void) {
  uint32_t hwnd = ARG(0);
  int cmd = (int32_t)ARG(1);
  struct sab_window* w = sab_window_from_hwnd(hwnd);
  if (!w) {
    g_eax = 0;
    return;
  }
  uint32_t was_visible = w->visible ? 1u : 0u;
  bool show = cmd != SW_HIDE;
  if (w->is_main && g_sab_sdl_window) {
    switch (cmd) {
      case SW_HIDE:
        SDL_HideWindow(g_sab_sdl_window);
        break;
      case SW_MINIMIZE:
      case SW_SHOWMINIMIZED:
      case SW_SHOWMINNOACTIVE:
        SDL_MinimizeWindow(g_sab_sdl_window);
        break;
      case SW_SHOWMAXIMIZED:
        SDL_MaximizeWindow(g_sab_sdl_window);
        break;
      case SW_RESTORE:
        SDL_RestoreWindow(g_sab_sdl_window);
        SDL_ShowWindow(g_sab_sdl_window);
        break;
      case SW_SHOWNOACTIVATE:
      case SW_SHOWNA:
        SDL_ShowWindow(g_sab_sdl_window);
        break;
      default:
        if (show) SDL_ShowWindow(g_sab_sdl_window);
        break;
    }
  }
  if (w->visible != show) {
    w->visible = show;
    sab_send_message(hwnd, WM_SHOWWINDOW, show ? 1 : 0, 0);
  }
  g_eax = was_visible;
}

static void api_update_window(void) {
  /* The game renders through DirectDraw; there is no GDI update region. */
  g_eax = 1;
}

static void api_set_window_pos(void) {
  uint32_t hwnd = ARG(0);
  uint32_t insert_after = ARG(1);
  int x = (int32_t)ARG(2);
  int y = (int32_t)ARG(3);
  int cx = (int32_t)ARG(4);
  int cy = (int32_t)ARG(5);
  uint32_t flags = ARG(6);
  struct sab_window* w = sab_window_from_hwnd(hwnd);
  if (!w) {
    g_eax = 0;
    return;
  }
  (void)insert_after;
  if (w->is_main && g_sab_sdl_window) {
    if (!(flags & SWP_NOMOVE)) {
      SDL_SetWindowPosition(g_sab_sdl_window, x, y);
      w->x = x;
      w->y = y;
      uint32_t lp = ((uint32_t)(uint16_t)y << 16) | (uint16_t)x;
      sab_send_message(hwnd, WM_MOVE, 0, lp);
    }
    if (!(flags & SWP_NOSIZE) && cx > 0 && cy > 0) {
      SDL_SetWindowSize(g_sab_sdl_window, cx, cy);
      sab_send_message(hwnd, WM_SIZE, SIZE_RESTORED,
                       ((uint32_t)(uint16_t)SAB_LOGICAL_HEIGHT << 16) | SAB_LOGICAL_WIDTH);
    }
    if (flags & SWP_SHOWWINDOW) SDL_ShowWindow(g_sab_sdl_window);
    if (flags & SWP_HIDEWINDOW) SDL_HideWindow(g_sab_sdl_window);
  } else {
    if (!(flags & SWP_NOMOVE)) {
      w->x = x;
      w->y = y;
    }
    if (!(flags & SWP_NOSIZE)) {
      w->width = cx;
      w->height = cy;
    }
  }
  g_eax = 1;
}

static void api_get_client_rect(void) {
  uint32_t hwnd = ARG(0);
  uint32_t rect_va = ARG(1);
  struct sab_window* w = sab_window_from_hwnd(hwnd);
  if (!rect_va) {
    g_eax = 0;
    return;
  }
  int cw, ch;
  sab_window_client_size(w, &cw, &ch);
  RECT r = {0, 0, cw, ch};
  memcpy(SAB_G2H(rect_va), &r, sizeof(r));
  g_eax = 1;
}

static void api_client_to_screen(void) {
  uint32_t hwnd = ARG(0);
  uint32_t point_va = ARG(1);
  if (!point_va || (hwnd && !sab_window_from_hwnd(hwnd))) {
    g_eax = 0;
    return;
  }
  POINT p;
  memcpy(&p, SAB_G2H(point_va), sizeof(p));
  int wx = 0, wy = 0;
  if (g_sab_sdl_window) {
    int wwidth, wheight;
    SDL_GetWindowPosition(g_sab_sdl_window, &wx, &wy);
    sab_main_window_pixel_size(&wwidth, &wheight);
    wx += (int)((float)p.x * (float)wwidth / SAB_LOGICAL_WIDTH);
    wy += (int)((float)p.y * (float)wheight / SAB_LOGICAL_HEIGHT);
  } else {
    wx = p.x;
    wy = p.y;
  }
  p.x = wx;
  p.y = wy;
  memcpy(SAB_G2H(point_va), &p, sizeof(p));
  g_eax = 1;
}

static void api_set_rect(void) {
  uint32_t rect_va = ARG(0);
  if (!rect_va) {
    g_eax = 0;
    return;
  }
  RECT r;
  r.left = (int32_t)ARG(1);
  r.top = (int32_t)ARG(2);
  r.right = (int32_t)ARG(3);
  r.bottom = (int32_t)ARG(4);
  memcpy(SAB_G2H(rect_va), &r, sizeof(r));
  g_eax = 1;
}

static void api_get_system_metrics(void) {
  int index = (int32_t)ARG(0);
  int value = 0;
  switch (index) {
    /* The game lays out its UI for the 640x480 logical display mode it sets
     * through DirectDraw. The SDL window is only a scaled presentation of
     * that mode, so the virtual screen metrics are the mode's, not the
     * desktop's. This also matches what a 640x480 exclusive-mode Windows
     * session would report. */
    case SM_CXSCREEN:
    case SM_CXFULLSCREEN:
    case SM_CXVIRTUALSCREEN:
      value = SAB_LOGICAL_WIDTH;
      break;
    case SM_CYSCREEN:
    case SM_CYFULLSCREEN:
    case SM_CYVIRTUALSCREEN:
      value = SAB_LOGICAL_HEIGHT;
      break;
    case SM_CXVSCROLL:
    case SM_CYHSCROLL:
    case SM_CYVSCROLL:
    case SM_CXHSCROLL:
      value = 17;
      break;
    case SM_CYCAPTION:
      value = 19;
      break;
    case SM_CXBORDER:
    case SM_CYBORDER:
    case SM_CXDLGFRAME:
    case SM_CYDLGFRAME:
      value = 1;
      break;
    case SM_CXICON:
    case SM_CYICON:
    case SM_CXCURSOR:
    case SM_CYCURSOR:
      value = 32;
      break;
    case SM_CYMENU:
      value = 19;
      break;
    case SM_MOUSEPRESENT:
    case SM_MOUSEWHEELPRESENT:
    case SM_SAMEDISPLAYFORMAT:
      value = 1;
      break;
    case SM_CXMIN:
      value = 112;
      break;
    case SM_CYMIN:
      value = 27;
      break;
    case SM_CXSIZE:
    case SM_CYSIZE:
      value = 16;
      break;
    case SM_CXFRAME:
    case SM_CYFRAME:
      value = 4;
      break;
    case SM_CXMINTRACK:
      value = 112;
      break;
    case SM_CYMINTRACK:
      value = 27;
      break;
    case SM_CXDOUBLECLK:
    case SM_CYDOUBLECLK:
      value = 4;
      break;
    case SM_CXICONSPACING:
    case SM_CYICONSPACING:
      value = 32;
      break;
    case SM_CMOUSEBUTTONS:
      value = 3;
      break;
    case SM_CMONITORS:
      value = 1;
      break;
    case SM_CXSMICON:
    case SM_CYSMICON:
    case SM_CXSMSIZE:
    case SM_CYSMSIZE:
      value = 16;
      break;
    case SM_CYSMCAPTION:
      value = 17;
      break;
    case SM_CXMINIMIZED:
      value = 160;
      break;
    case SM_CYMINIMIZED:
      value = 28;
      break;
    case SM_CXMAXTRACK:
    case SM_CXMAXIMIZED:
      value = SAB_LOGICAL_WIDTH;
      break;
    case SM_CYMAXTRACK:
    case SM_CYMAXIMIZED:
      value = SAB_LOGICAL_HEIGHT;
      break;
    case SM_CXDRAG:
    case SM_CYDRAG:
      value = 4;
      break;
    case SM_CXMENUCHECK:
    case SM_CYMENUCHECK:
      value = 13;
      break;
    case SM_CXFOCUSBORDER:
    case SM_CYFOCUSBORDER:
      value = 1;
      break;
    case SM_XVIRTUALSCREEN:
    case SM_YVIRTUALSCREEN:
      value = 0;
      break;
    default:
      value = 0;
      break;
  }
  g_eax = (uint32_t)value;
}

static void api_find_window(void) {
  const char* class_name = guest_string(ARG(0));
  const char* title = guest_string(ARG(1));
  g_eax = 0;
  for (int i = 0; i < SAB_MAX_WINDOWS; ++i) {
    struct sab_window* w = &g_windows[i];
    if (!w->used) continue;
    if (class_name[0] && strcasecmp(w->class_name, class_name) != 0) continue;
    if (title[0] && strcasecmp(w->title, title) != 0) continue;
    g_eax = w->hwnd;
    return;
  }
}

static void api_is_iconic(void) {
  struct sab_window* w = sab_window_from_hwnd(ARG(0));
  if (!w || !w->is_main || !g_sab_sdl_window) {
    g_eax = 0;
    return;
  }
  g_eax = (SDL_GetWindowFlags(g_sab_sdl_window) & SDL_WINDOW_MINIMIZED) ? 1 : 0;
}

static void api_get_window_dc(void) {
  g_eax = sab_gdi_create_window_dc(ARG(0));
}

static void api_release_dc(void) {
  g_eax = (uint32_t)sab_gdi_release_dc(ARG(1));
}

static void api_message_box(void) {
  uint32_t hwnd = ARG(0);
  const char* text = guest_string(ARG(1));
  const char* caption = guest_string(ARG(2));
  uint32_t type = ARG(3);
  (void)hwnd;
  char text8[4096], caption8[512];
  sab_cp1252_to_utf8(text, text8, sizeof(text8));
  sab_cp1252_to_utf8(caption[0] ? caption : "Secret Agent Barbie", caption8, sizeof(caption8));
  SDL_MessageBoxFlags flags = SDL_MESSAGEBOX_INFORMATION;
  if ((type & 0xF0) == MB_ICONERROR) flags = SDL_MESSAGEBOX_ERROR;
  else if ((type & 0xF0) == MB_ICONWARNING) flags = SDL_MESSAGEBOX_WARNING;
  SDL_ShowSimpleMessageBox(flags, caption8, text8, g_sab_sdl_window);
  /* Every MessageBox style used by the game was informational or fatal. */
  g_eax = IDOK;
}

const struct sab_export g_sab_user32_window_exports[] = {
    {"USER32.DLL", "RegisterClassExA", 0, api_register_class_ex, 4},
    {"USER32.DLL", "UnregisterClassA", 0, api_unregister_class, 8},
    {"USER32.DLL", "CreateWindowExA", 0, api_create_window_ex, 48},
    {"USER32.DLL", "DestroyWindow", 0, api_destroy_window, 4},
    {"USER32.DLL", "DefWindowProcA", 0, api_def_window_proc, 16},
    {"USER32.DLL", "SendMessageA", 0, api_send_message, 16},
    {"USER32.DLL", "ShowWindow", 0, api_show_window, 8},
    {"USER32.DLL", "UpdateWindow", 0, api_update_window, 4},
    {"USER32.DLL", "SetWindowPos", 0, api_set_window_pos, 28},
    {"USER32.DLL", "GetClientRect", 0, api_get_client_rect, 8},
    {"USER32.DLL", "ClientToScreen", 0, api_client_to_screen, 8},
    {"USER32.DLL", "SetRect", 0, api_set_rect, 20},
    {"USER32.DLL", "GetSystemMetrics", 0, api_get_system_metrics, 4},
    {"USER32.DLL", "FindWindowA", 0, api_find_window, 8},
    {"USER32.DLL", "IsIconic", 0, api_is_iconic, 4},
    {"USER32.DLL", "GetWindowDC", 0, api_get_window_dc, 4},
    {"USER32.DLL", "ReleaseDC", 0, api_release_dc, 8},
    {"USER32.DLL", "MessageBoxA", 0, api_message_box, 16},
};

/* Pull in the exports defined by the other translation units. */
extern const struct sab_export g_sab_user32_extra_exports[];
extern const size_t g_sab_user32_extra_export_count;

void sab_register_user32(void) {
  sab_register_exports(g_sab_user32_window_exports,
                       sizeof(g_sab_user32_window_exports) /
                           sizeof(g_sab_user32_window_exports[0]));
  sab_register_exports(g_sab_user32_queue_exports, g_sab_user32_queue_export_count);
  sab_register_exports(g_sab_user32_extra_exports, g_sab_user32_extra_export_count);
  sab_register_exports(g_sab_user32_gdi_exports, g_sab_user32_gdi_export_count);
}

/* ── gfx.h window accessors ────────────────────────────────────────────── */
SDL_Window* sab_main_window(void) { return g_sab_sdl_window; }
uint32_t sab_main_hwnd(void) { return g_sab_main_hwnd; }
