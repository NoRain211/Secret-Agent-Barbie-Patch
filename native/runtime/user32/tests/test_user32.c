/* Unit tests for runtime/user32. Every test runs headless with the SDL dummy
 * video driver and no game files (see CMakeLists.txt). */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "sab/gfx.h"
#include "sab/testsupport.h"
#include "sab_gdi.h"
#include "win32.h"

static uint32_t msg_va;
static uint32_t title_va;
static uint32_t class_name_va;

struct recorded_msg {
  uint32_t hwnd, msg, wparam, lparam;
};
static struct recorded_msg g_recorded[512];
static int g_recorded_count;
static uint32_t g_create_lparam;

static uint32_t export_u32(const char* name) {
  uint32_t va = sab_lookup_export("USER32.DLL", name, 0);
  if (!va) sab_fatal("missing USER32 export %s", name);
  return va;
}

static uint32_t export_gdi(const char* name) {
  uint32_t va = sab_lookup_export("GDI32.DLL", name, 0);
  if (!va) sab_fatal("missing GDI32 export %s", name);
  return va;
}

static void test_wndproc(void) {
  uint32_t hwnd = ARG(0), msg = ARG(1), wparam = ARG(2), lparam = ARG(3);
  if (g_recorded_count < (int)(sizeof(g_recorded) / sizeof(g_recorded[0]))) {
    g_recorded[g_recorded_count++] = (struct recorded_msg){hwnd, msg, wparam, lparam};
  }
  if (msg == WM_NCCREATE) {
    g_create_lparam = lparam;
    g_eax = 1;
    return;
  }
  if (msg == WM_CREATE) {
    g_eax = 0;
    return;
  }
  g_eax = 0;
}

static void setup(void) {
  setenv("SDL_VIDEODRIVER", "dummy", 1);
  setenv("SDL_AUDIODRIVER", "dummy", 1);
  sab_test_init();
  SAB_CHECK(SDL_Init(SDL_INIT_VIDEO));
  sab_register_user32();
  msg_va = sab_guest_alloc(sizeof(MSG), 8);
  title_va = sab_guest_strdup("SabTestWindow");
  class_name_va = sab_guest_strdup("SabTestClass");
}

static void drain_messages(void) {
  while (sab_test_call(export_u32("PeekMessageA"), 5, msg_va, 0, 0, 0, PM_REMOVE)) {
  }
  g_recorded_count = 0;
}

static uint32_t peek(void);

static void pump_dispatch(void) {
  g_recorded_count = 0;
  while (peek()) {
    MSG m;
    memcpy(&m, SAB_G2H(msg_va), sizeof(m));
    if (m.message == WM_QUIT) continue;
    sab_test_call(export_u32("TranslateMessage"), 1, msg_va);
    sab_test_call(export_u32("DispatchMessageA"), 1, msg_va);
  }
}

static uint32_t register_test_class(void) {
  uint32_t proc_va = sab_register_host_fn("test_wndproc", test_wndproc, 16);
  uint32_t cls_va = sab_guest_alloc(sizeof(WNDCLASSEXA), 8);
  memset(SAB_G2H(cls_va), 0, sizeof(WNDCLASSEXA));
  sab_wr32(cls_va + 0, sizeof(WNDCLASSEXA));
  sab_wr32(cls_va + 8, proc_va);
  sab_wr32(cls_va + 40, class_name_va);
  uint32_t atom = sab_test_call(export_u32("RegisterClassExA"), 1, cls_va);
  SAB_CHECK(atom != 0);
  return atom;
}

static uint32_t create_test_window(uint32_t style) {
  uint32_t hwnd = sab_test_call(export_u32("CreateWindowExA"), 12, 0, class_name_va,
                                title_va, style, 100, 100, 640, 480, 0, 0, 0, 0);
  SAB_CHECK(hwnd != 0);
  return hwnd;
}

static bool saw_message(uint32_t msg) {
  for (int i = 0; i < g_recorded_count; ++i) {
    if (g_recorded[i].msg == msg) return true;
  }
  return false;
}

static int message_index(uint32_t msg) {
  for (int i = 0; i < g_recorded_count; ++i) {
    if (g_recorded[i].msg == msg) return i;
  }
  return -1;
}

static void push_key(SDL_Scancode sc, SDL_Keycode key, SDL_Keymod mod, bool down) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.windowID = SDL_GetWindowID(sab_main_window());
  e.key.scancode = sc;
  e.key.key = key;
  e.key.mod = mod;
  e.key.down = down;
  SAB_CHECK(SDL_PushEvent(&e));
}

static void push_mouse_motion(float x, float y) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.windowID = SDL_GetWindowID(sab_main_window());
  e.motion.x = x;
  e.motion.y = y;
  SAB_CHECK(SDL_PushEvent(&e));
}

static void push_mouse_button(Uint8 button, bool down, float x, float y) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  e.button.windowID = SDL_GetWindowID(sab_main_window());
  e.button.button = button;
  e.button.down = down;
  e.button.x = x;
  e.button.y = y;
  SAB_CHECK(SDL_PushEvent(&e));
}

static uint32_t peek(void) {
  return sab_test_call(export_u32("PeekMessageA"), 5, msg_va, 0, 0, 0, PM_REMOVE);
}

/* ── window ────────────────────────────────────────────────────────────── */
static void test_window(void) {
  register_test_class();
  uint32_t hwnd = create_test_window(WS_OVERLAPPEDWINDOW);
  SAB_CHECK(hwnd == sab_main_hwnd());
  SAB_CHECK(sab_main_window() != NULL);
  SAB_CHECK(saw_message(WM_GETMINMAXINFO));
  SAB_CHECK(saw_message(WM_NCCREATE));
  SAB_CHECK(saw_message(WM_NCCALCSIZE));
  SAB_CHECK(saw_message(WM_CREATE));
  int i_minmax = message_index(WM_GETMINMAXINFO);
  int i_nccreate = message_index(WM_NCCREATE);
  int i_nccalc = message_index(WM_NCCALCSIZE);
  int i_create = message_index(WM_CREATE);
  SAB_CHECK(i_minmax < i_nccreate);
  SAB_CHECK(i_nccreate < i_nccalc);
  SAB_CHECK(i_nccalc < i_create);

  CREATESTRUCTA cs;
  memcpy(&cs, SAB_G2H(g_create_lparam), sizeof(cs));
  SAB_CHECK(cs.lpszName == title_va);
  SAB_CHECK(cs.lpszClass == class_name_va);
  SAB_CHECK(cs.cx == 640 && cs.cy == 480);

  uint32_t rect_va = sab_guest_alloc(sizeof(RECT), 4);
  SAB_CHECK(sab_test_call(export_u32("GetClientRect"), 2, hwnd, rect_va) == 1);
  RECT rect;
  memcpy(&rect, SAB_G2H(rect_va), sizeof(rect));
  SAB_CHECK(rect.left == 0 && rect.top == 0);
  SAB_CHECK(rect.right == 640 && rect.bottom == 480);

  SAB_CHECK(sab_test_call(export_u32("FindWindowA"), 2, class_name_va, title_va) == hwnd);
  SAB_CHECK(sab_test_call(export_u32("FindWindowA"), 2, 0, 0) == hwnd);

  SAB_CHECK(sab_test_call(export_u32("ShowWindow"), 2, hwnd, SW_SHOW) == 0);
  SAB_CHECK(sab_test_call(export_u32("ShowWindow"), 2, hwnd, SW_HIDE) == 1);
  SAB_CHECK(sab_test_call(export_u32("ShowWindow"), 2, hwnd, SW_SHOW) == 0);

  uint32_t point_va = sab_guest_alloc(sizeof(POINT), 4);
  POINT pt = {10, 20};
  memcpy(SAB_G2H(point_va), &pt, sizeof(pt));
  SAB_CHECK(sab_test_call(export_u32("ClientToScreen"), 2, hwnd, point_va) == 1);
  memcpy(&pt, SAB_G2H(point_va), sizeof(pt));
  SAB_CHECK(pt.x != 10 || pt.y != 20);

  SAB_CHECK(sab_test_call(export_u32("SetRect"), 5, rect_va, 1, 2, 3, 4) == 1);
  memcpy(&rect, SAB_G2H(rect_va), sizeof(rect));
  SAB_CHECK(rect.left == 1 && rect.top == 2 && rect.right == 3 && rect.bottom == 4);

  SAB_CHECK(sab_test_call(export_u32("UpdateWindow"), 1, hwnd) == 1);
  SAB_CHECK(sab_test_call(export_u32("IsIconic"), 1, hwnd) == 0);
  SAB_CHECK(sab_test_call(export_u32("FindWindowA"), 2, class_name_va,
                          sab_guest_strdup("no such title")) == 0);
  g_recorded_count = 0;
  SAB_CHECK(sab_test_call(export_u32("SendMessageA"), 4, hwnd, WM_APP + 1, 11, 22) == 0);
  SAB_CHECK(g_recorded_count == 1);
  SAB_CHECK(g_recorded[0].msg == WM_APP + 1);
  SAB_CHECK(g_recorded[0].wparam == 11 && g_recorded[0].lparam == 22);

  SAB_CHECK(sab_test_call(export_u32("DestroyWindow"), 1, hwnd) == 1);
  SAB_CHECK(sab_main_hwnd() == 0);
  SAB_CHECK(sab_main_window() == NULL);
}

/* ── message queue and input ───────────────────────────────────────────── */
static void test_queue(void) {
  register_test_class();
  uint32_t hwnd = create_test_window(WS_OVERLAPPEDWINDOW);
  drain_messages();

  int ww = 0, wh = 0;
  SAB_CHECK(SDL_GetWindowSize(sab_main_window(), &ww, &wh));

  /* Key down → WM_KEYDOWN with the PC set-1 scan code and WM_CHAR through
   * TranslateMessage. PM_NOREMOVE leaves the message queued. */
  push_key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
  SAB_CHECK(sab_test_call(export_u32("PeekMessageA"), 5, msg_va, 0, 0, 0,
                          PM_NOREMOVE) == 1);
  MSG first_peek;
  memcpy(&first_peek, SAB_G2H(msg_va), sizeof(first_peek));
  SAB_CHECK(first_peek.message == WM_KEYDOWN);
  SAB_CHECK(peek() == 1);
  MSG msg;
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.hwnd == hwnd);
  SAB_CHECK(msg.message == WM_KEYDOWN);
  SAB_CHECK(msg.wParam == 'A');
  SAB_CHECK(((msg.lParam >> 16) & 0xFF) == 0x1E);

  SAB_CHECK(sab_test_call(export_u32("TranslateMessage"), 1, msg_va) == 1);
  SAB_CHECK(peek() == 1);
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.message == WM_CHAR);
  SAB_CHECK(msg.wParam == 'a');

  g_recorded_count = 0;
  SAB_CHECK(sab_test_call(export_u32("DispatchMessageA"), 1, msg_va) == 0);
  SAB_CHECK(saw_message(WM_CHAR));
  SAB_CHECK(g_recorded[0].wparam == 'a');

  /* Shifted key gets the shifted character. */
  push_key(SDL_SCANCODE_B, SDLK_B, SDL_KMOD_LSHIFT, true);
  SAB_CHECK(peek() == 1);
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.message == WM_KEYDOWN);
  SAB_CHECK(msg.wParam == 'B');
  SAB_CHECK(sab_test_call(export_u32("TranslateMessage"), 1, msg_va) == 1);
  SAB_CHECK(peek() == 1);
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.message == WM_CHAR && msg.wParam == 'B');

  /* Mouse coordinates are mapped from window pixels to the logical 640x480
   * client area. */
  push_mouse_motion((float)ww / 2.0f, (float)wh / 2.0f);
  SAB_CHECK(peek() == 1);
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.message == WM_MOUSEMOVE);
  SAB_CHECK((int)(int16_t)(msg.lParam & 0xFFFF) == 320);
  SAB_CHECK((int)(int16_t)(msg.lParam >> 16) == 240);

  push_mouse_button(SDL_BUTTON_LEFT, true, 100.0f, 50.0f);
  SAB_CHECK(peek() == 1);
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.message == WM_LBUTTONDOWN);
  SAB_CHECK((int)(int16_t)(msg.lParam & 0xFFFF) ==
            (int)(100.0f * 640.0f / (float)ww));

  /* Focus, resize and close requests. */
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
  e.window.windowID = SDL_GetWindowID(sab_main_window());
  sab_user32_inject_event(&e);
  pump_dispatch();
  SAB_CHECK(saw_message(WM_ACTIVATEAPP));
  SAB_CHECK(saw_message(WM_SETFOCUS));

  memset(&e, 0, sizeof(e));
  e.type = SDL_EVENT_WINDOW_RESIZED;
  e.window.windowID = SDL_GetWindowID(sab_main_window());
  e.window.data1 = 640;
  e.window.data2 = 480;
  sab_user32_inject_event(&e);
  pump_dispatch();
  SAB_CHECK(saw_message(WM_SIZE));

  memset(&e, 0, sizeof(e));
  e.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  e.window.windowID = SDL_GetWindowID(sab_main_window());
  sab_user32_inject_event(&e);
  pump_dispatch();
  SAB_CHECK(saw_message(WM_CLOSE));

  /* PostQuitMessage produces a thread message. */
  SAB_CHECK(sab_test_call(export_u32("PostQuitMessage"), 1, 7) == 0);
  SAB_CHECK(sab_test_call(export_u32("PeekMessageA"), 5, msg_va, 0, 0, 0, PM_REMOVE) == 1);
  memcpy(&msg, SAB_G2H(msg_va), sizeof(msg));
  SAB_CHECK(msg.message == WM_QUIT);
  SAB_CHECK(msg.wParam == 7);

  sab_test_call(export_u32("DestroyWindow"), 1, hwnd);
}

/* ── keyboard state ────────────────────────────────────────────────────── */
static void test_keys(void) {
  register_test_class();
  uint32_t hwnd = create_test_window(WS_OVERLAPPEDWINDOW);
  drain_messages();

  push_key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, true);
  sab_pump_events();
  uint32_t state = sab_test_call(export_u32("GetAsyncKeyState"), 1, 'A');
  SAB_CHECK((state & 0x8000) != 0);
  SAB_CHECK((state & 1) != 0);
  state = sab_test_call(export_u32("GetAsyncKeyState"), 1, 'A');
  SAB_CHECK((state & 0x8000) != 0);
  SAB_CHECK((state & 1) == 0);

  SAB_CHECK(sab_test_call(export_u32("GetAsyncKeyState"), 1, 'Z') == 0);

  push_key(SDL_SCANCODE_A, SDLK_A, SDL_KMOD_NONE, false);
  sab_pump_events();
  SAB_CHECK(sab_test_call(export_u32("GetAsyncKeyState"), 1, 'A') == 0);

  /* Alt+Enter is swallowed by the host fullscreen toggle. */
  drain_messages();
  push_key(SDL_SCANCODE_RETURN, SDLK_RETURN, SDL_KMOD_LALT, true);
  sab_pump_events();
  SAB_CHECK(peek() == 0);

  sab_test_call(export_u32("DestroyWindow"), 1, hwnd);
}

/* ── wsprintfA ─────────────────────────────────────────────────────────── */
static void test_wsprintf(void) {
  uint32_t out_va = sab_guest_alloc(1024, 4);
  uint32_t fmt_va = sab_guest_strdup("%d|%u|%x|%08X|%s|%c|%5d|%-5d|%p|%%");
  uint32_t str_va = sab_guest_strdup("abc");
  int n = (int)sab_test_call(export_u32("wsprintfA"), 11, out_va, fmt_va, -42u, 42u,
                             0xBEEFu, 0xBEEFu, str_va, 'Z', 7, 7, 0x1234u);
  const char* result = (const char*)SAB_G2H(out_va);
  SAB_CHECK(n == (int)strlen(result));
  SAB_CHECK(strcmp(result, "-42|42|beef|0000BEEF|abc|Z|    7|7    |0x001234|%") == 0);

  uint32_t fmt2 = sab_guest_strdup("%7.5d|%-6s|%#x|%+d");
  uint32_t str2 = sab_guest_strdup("xy");
  sab_test_call(export_u32("wsprintfA"), 7, out_va, fmt2, 123, str2, 0x2A, 5);
  SAB_CHECK(strcmp((const char*)SAB_G2H(out_va), "  00123|xy    |0x2a|+5") == 0);
}

/* ── GDI text and DIB sections ─────────────────────────────────────────── */
static uint32_t count_nonzero(const uint8_t* pixels, int w, int h, int pitch) {
  uint32_t n = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const uint8_t* p = pixels + (size_t)y * pitch + (size_t)x * 4;
      if (p[0] || p[1] || p[2]) ++n;
    }
  }
  return n;
}

static void test_gdi(void) {
  register_test_class();
  uint32_t hwnd = create_test_window(WS_OVERLAPPEDWINDOW);
  (void)hwnd;
  uint32_t dc = sab_test_call(export_gdi("CreateCompatibleDC"), 1, 0);
  SAB_CHECK(dc != 0);

  uint32_t pbmi = sab_guest_alloc(64, 4);
  uint32_t ppv = sab_guest_alloc(4, 4);
  memset(SAB_G2H(pbmi), 0, 64);
  BITMAPINFOHEADER bi;
  memset(&bi, 0, sizeof(bi));
  bi.biSize = sizeof(bi);
  bi.biWidth = 200;
  bi.biHeight = -64; /* top-down */
  bi.biPlanes = 1;
  bi.biBitCount = 32;
  memcpy(SAB_G2H(pbmi), &bi, sizeof(bi));

  uint32_t hbm = sab_test_call(export_gdi("CreateDIBSection"), 6, dc, pbmi, 0, ppv, 0, 0);
  SAB_CHECK(hbm != 0);
  uint32_t bits = sab_rd32(ppv);
  SAB_CHECK(bits != 0);
  SAB_CHECK(count_nonzero(SAB_G2H(bits), 200, 64, 800) == 0);

  SAB_CHECK(sab_test_call(export_gdi("SelectObject"), 2, dc, hbm) == 0);
  uint32_t font = sab_test_call(export_gdi("CreateFontA"), 14, -24, 0, 0, 0, 700, 0, 0,
                                0, 1, 0, 0, 4, 0, sab_guest_strdup("Arial"));
  SAB_CHECK(font != 0);
  SAB_CHECK(sab_test_call(export_gdi("SelectObject"), 2, dc, font) == 0);
  SAB_CHECK(sab_test_call(export_gdi("SetTextColor"), 2, dc, 0x000000FFu) == 0);
  SAB_CHECK(sab_test_call(export_gdi("SetBkColor"), 2, dc, 0x00FFFFFFu) == 0x00FFFFFFu);
  SAB_CHECK(sab_test_call(export_gdi("SetBkMode"), 2, dc, 1) == 2);

  uint32_t text_va = sab_guest_alloc(16, 2);
  sab_wr16(text_va + 0, 'H');
  sab_wr16(text_va + 2, 'e');
  sab_wr16(text_va + 4, 'l');
  sab_wr16(text_va + 6, 'l');
  sab_wr16(text_va + 8, 'o');

  SAB_CHECK(sab_test_call(export_gdi("TextOutW"), 5, dc, 4, 4, text_va, 5) == 1);
  uint32_t drawn = count_nonzero(SAB_G2H(bits), 200, 64, 800);
  SAB_CHECK(drawn > 20);

  uint32_t size_va = sab_guest_alloc(sizeof(SIZE32), 4);
  SAB_CHECK(sab_test_call(export_gdi("GetTextExtentPoint32W"), 4, dc, text_va, 5,
                          size_va) == 1);
  SIZE32 size;
  memcpy(&size, SAB_G2H(size_va), sizeof(size));
  SAB_CHECK(size.x > 20);
  SAB_CHECK(size.y >= 16);

  /* All pixels live inside the reported extent. */
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 200; ++x) {
      const uint8_t* p = SAB_G2H(bits) + (size_t)y * 800 + (size_t)x * 4;
      if (p[0] || p[1] || p[2]) {
        SAB_CHECK(x >= 4 && x < 4 + size.x + 2);
        SAB_CHECK(y >= 2 && y < 4 + size.y);
      }
    }
  }

  /* Shorter strings have a smaller extent. */
  uint32_t short_va = sab_guest_alloc(8, 2);
  sab_wr16(short_va, 'H');
  sab_wr16(short_va + 2, 'i');
  uint32_t size2_va = sab_guest_alloc(sizeof(SIZE32), 4);
  SAB_CHECK(sab_test_call(export_gdi("GetTextExtentPoint32W"), 4, dc, short_va, 2,
                          size2_va) == 1);
  SIZE32 size2;
  memcpy(&size2, SAB_G2H(size2_va), sizeof(size2));
  SAB_CHECK(size2.x > 0 && size2.x < size.x);

  /* Opaque background fills the cell. */
  SAB_CHECK(sab_test_call(export_gdi("SetBkMode"), 2, dc, 2) == 1);
  SAB_CHECK(sab_test_call(export_gdi("SetBkColor"), 2, dc, 0x0000FF00u) == 0x00FFFFFFu);
  SAB_CHECK(sab_test_call(export_gdi("TextOutW"), 5, dc, 4, 40, short_va, 2) == 1);
  const uint8_t* px = SAB_G2H(bits) + (size_t)40 * 800 + (size_t)4 * 4;
  SAB_CHECK(px[0] == 0 && px[1] == 0xFF && px[2] == 0);

  DIBSECTION ds;
  uint32_t ds_va = sab_guest_alloc(sizeof(ds), 8);
  uint32_t got = sab_test_call(export_gdi("GetObjectA"), 3, hbm, (uint32_t)sizeof(ds),
                               ds_va);
  SAB_CHECK(got == sizeof(ds));
  memcpy(&ds, SAB_G2H(ds_va), sizeof(ds));
  SAB_CHECK(ds.dsBm.bmWidth == 200);
  SAB_CHECK(ds.dsBm.bmHeight == -64);
  SAB_CHECK(ds.dsBm.bmBitsPixel == 32);
  SAB_CHECK(ds.dsBm.bmBits == bits);
  SAB_CHECK(ds.dsBmih.biBitCount == 32);

  /* A bottom-up 16-bpp DIB exercises the GDI 5-5-5 default masks and the
   * inverted row addressing used by Windows bitmaps. */
  uint32_t pbmi16 = sab_guest_alloc(64, 4);
  uint32_t ppv16 = sab_guest_alloc(4, 4);
  BITMAPINFOHEADER bi16;
  memset(&bi16, 0, sizeof(bi16));
  bi16.biSize = sizeof(bi16);
  bi16.biWidth = 120;
  bi16.biHeight = 40;
  bi16.biPlanes = 1;
  bi16.biBitCount = 16;
  memcpy(SAB_G2H(pbmi16), &bi16, sizeof(bi16));
  uint32_t hbm16 = sab_test_call(export_gdi("CreateDIBSection"), 6, dc, pbmi16, 0,
                                 ppv16, 0, 0);
  SAB_CHECK(hbm16 != 0);
  uint32_t bits16 = sab_rd32(ppv16);
  SAB_CHECK(bits16 != 0);
  SAB_CHECK(sab_test_call(export_gdi("SelectObject"), 2, dc, hbm16) == hbm);
  SAB_CHECK(sab_test_call(export_gdi("SetBkMode"), 2, dc, 1) == 2);
  SAB_CHECK(sab_test_call(export_gdi("SetTextColor"), 2, dc, 0x000000FFu) == 0x000000FFu);
  SAB_CHECK(sab_test_call(export_gdi("TextOutW"), 5, dc, 2, 2, short_va, 2) == 1);
  uint32_t size16_va = sab_guest_alloc(sizeof(SIZE32), 4);
  SAB_CHECK(sab_test_call(export_gdi("GetTextExtentPoint32W"), 4, dc, short_va, 2,
                          size16_va) == 1);
  SIZE32 size16;
  memcpy(&size16, SAB_G2H(size16_va), sizeof(size16));
  SAB_CHECK(size16.x > 0 && size16.y >= 12);
  int lit = 0;
  for (int y = 0; y < 40; ++y) {
    for (int x = 0; x < 120; ++x) {
      uint16_t v;
      memcpy(&v, SAB_G2H(bits16) + (size_t)y * 240 + (size_t)x * 2, 2);
      if (!v) continue;
      ++lit;
      int logical_y = 39 - y;
      SAB_CHECK(x >= 2 && x <= 2 + size16.x);
      SAB_CHECK(logical_y >= 2 && logical_y < 2 + size16.y);
    }
  }
  SAB_CHECK(lit > 5);
  SAB_CHECK(sab_test_call(export_gdi("SelectObject"), 2, dc, hbm) == hbm16);
  SAB_CHECK(sab_test_call(export_gdi("DeleteObject"), 1, hbm16) == 1);

  SAB_CHECK(sab_test_call(export_gdi("GetDeviceCaps"), 2, dc, 12) == 16);
  SAB_CHECK(sab_test_call(export_gdi("GetDeviceCaps"), 2, dc, 88) == 96);
  SAB_CHECK(sab_test_call(export_gdi("GetDeviceCaps"), 2, dc, 8) == 640);
  SAB_CHECK(sab_test_call(export_gdi("GdiFlush"), 0) == 1);

  SAB_CHECK(sab_test_call(export_gdi("DeleteObject"), 1, font) == 1);
  SAB_CHECK(sab_test_call(export_gdi("DeleteObject"), 1, hbm) == 1);
  SAB_CHECK(sab_test_call(export_gdi("DeleteDC"), 1, dc) == 1);
  sab_test_call(export_u32("DestroyWindow"), 1, hwnd);
}

/* ── LoadImageA from a BMP file ────────────────────────────────────────── */
static void write_u16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void write_u32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static void test_bitmap(void) {
  register_test_class();
  uint32_t hwnd = create_test_window(WS_OVERLAPPEDWINDOW);
  (void)hwnd;

  const char* path = "/tmp/opencode/sab_user32_test.bmp";
  mkdir("/tmp/opencode", 0777);
  FILE* f = fopen(path, "wb");
  SAB_CHECK(f != NULL);
  const int w = 3, h = 2;
  const int pitch = 12; /* (3 * 3 + 3) & ~3 */
  uint8_t header[54];
  memset(header, 0, sizeof(header));
  header[0] = 'B';
  header[1] = 'M';
  write_u32(header + 2, 54 + pitch * h);
  write_u32(header + 10, 54);
  write_u32(header + 14, 40);
  write_u32(header + 18, (uint32_t)w);
  write_u32(header + 22, (uint32_t)h);
  write_u16(header + 26, 1);
  write_u16(header + 28, 24);
  write_u32(header + 34, (uint32_t)(pitch * h));
  SAB_CHECK(fwrite(header, 1, sizeof(header), f) == sizeof(header));
  uint8_t row_bottom[12] = {255, 0, 0, 255, 0, 0, 255, 0, 0, 0, 0, 0}; /* blue */
  uint8_t row_top[12] = {0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0};    /* red */
  SAB_CHECK(fwrite(row_bottom, 1, sizeof(row_bottom), f) == sizeof(row_bottom));
  SAB_CHECK(fwrite(row_top, 1, sizeof(row_top), f) == sizeof(row_top));
  fclose(f);

  uint32_t path_va = sab_guest_strdup(path);
  uint32_t hbm = sab_test_call(export_u32("LoadImageA"), 6, 0, path_va, IMAGE_BITMAP,
                               0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
  SAB_CHECK(hbm != 0);

  uint32_t bm_va = sab_guest_alloc(sizeof(BITMAP), 8);
  SAB_CHECK(sab_test_call(export_gdi("GetObjectA"), 3, hbm, (uint32_t)sizeof(BITMAP),
                          bm_va) == sizeof(BITMAP));
  BITMAP bm;
  memcpy(&bm, SAB_G2H(bm_va), sizeof(bm));
  SAB_CHECK(bm.bmWidth == w);
  SAB_CHECK(bm.bmHeight == h);
  SAB_CHECK(bm.bmBitsPixel == 24);
  SAB_CHECK(bm.bmBits != 0);
  const uint8_t* pixels = SAB_G2H(bm.bmBits);
  SAB_CHECK(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 0); /* bottom blue */

  SAB_CHECK(sab_test_call(export_u32("DestroyIcon"), 1,
                          sab_test_call(export_u32("LoadImageA"), 6, 0, 0,
                                        IMAGE_ICON, 0, 0, 0)) == 1);
  SAB_CHECK(sab_test_call(export_gdi("DeleteObject"), 1, hbm) == 1);
  remove(path);
  sab_test_call(export_u32("DestroyWindow"), 1, hwnd);
}

/* ── system metrics, cursor and ShowCursor ─────────────────────────────── */
static void test_sysmetrics(void) {
  register_test_class();
  uint32_t hwnd = create_test_window(WS_OVERLAPPEDWINDOW);
  SAB_CHECK(sab_test_call(export_u32("GetSystemMetrics"), 1, SM_CXSCREEN) == 640);
  SAB_CHECK(sab_test_call(export_u32("GetSystemMetrics"), 1, SM_CYSCREEN) == 480);
  SAB_CHECK(sab_test_call(export_u32("GetSystemMetrics"), 1, SM_CXFULLSCREEN) == 640);
  SAB_CHECK(sab_test_call(export_u32("GetSystemMetrics"), 1, SM_CYFULLSCREEN) == 480);
  SAB_CHECK(sab_test_call(export_u32("GetSystemMetrics"), 1, SM_MOUSEPRESENT) == 1);
  SAB_CHECK(sab_test_call(export_u32("GetSystemMetrics"), 1, SM_CMONITORS) == 1);

  uint32_t pt_va = sab_guest_alloc(sizeof(POINT), 4);
  SAB_CHECK(sab_test_call(export_u32("SetCursorPos"), 2, 100, 50) == 1);
  SAB_CHECK(sab_test_call(export_u32("GetCursorPos"), 1, pt_va) == 1);
  POINT p;
  memcpy(&p, SAB_G2H(pt_va), sizeof(p));
  SAB_CHECK(p.x == 100 && p.y == 50);

  int before = (int)sab_test_call(export_u32("ShowCursor"), 1, 0);
  int hidden = (int)sab_test_call(export_u32("ShowCursor"), 1, 0);
  SAB_CHECK(hidden == before - 1);
  SAB_CHECK((int)sab_test_call(export_u32("ShowCursor"), 1, 1) == before);
  if (before < 0) SAB_CHECK((int)sab_test_call(export_u32("ShowCursor"), 1, 1) == before + 1);
  SAB_CHECK(sab_test_call(export_u32("GetDesktopWindow"), 0) == HWND_DESKTOP);
  uint32_t wdc = sab_test_call(export_u32("GetWindowDC"), 1, hwnd);
  SAB_CHECK(wdc != 0);
  SAB_CHECK(sab_test_call(export_u32("ReleaseDC"), 2, hwnd, wdc) == 1);

  sab_test_call(export_u32("DestroyWindow"), 1, hwnd);
}

int main(int argc, char** argv) {
  setup();
  const char* test = argc > 1 ? argv[1] : "";
  if (strcmp(test, "window") == 0) test_window();
  else if (strcmp(test, "queue") == 0) test_queue();
  else if (strcmp(test, "keys") == 0) test_keys();
  else if (strcmp(test, "wsprintf") == 0) test_wsprintf();
  else if (strcmp(test, "gdi") == 0) test_gdi();
  else if (strcmp(test, "bitmap") == 0) test_bitmap();
  else if (strcmp(test, "sysmetrics") == 0) test_sysmetrics();
  else sab_fatal("unknown test '%s'", test);
  SDL_Quit();
  return 0;
}
