/* USER32 message queue, event pump and keyboard/mouse translation. */
#include "win32.h"

#include <stdio.h>

/* Weak default: runtime/dinput provides the real implementation. */
__attribute__((weak)) void sab_input_handle_event(const SDL_Event* event) { (void)event; }

struct queued_msg {
  MSG msg;
  uint16_t ch; /* WM_CHAR text produced by TranslateMessage, 0 if none */
};

static struct queued_msg g_queue[SAB_MAX_QUEUED_MSGS];
static int g_queue_count;
static bool g_pumping;
static bool g_focus_lost;
static uint32_t g_next_click_time[3];
static int g_next_click_count[3];

uint32_t g_sab_focus_hwnd;
bool g_sab_quit_pending;

bool g_sab_last_peek_valid;
uint32_t g_sab_last_peek_hwnd, g_sab_last_peek_msg;
uint32_t g_sab_last_peek_wparam, g_sab_last_peek_lparam;
uint16_t g_sab_last_peek_char;

int g_sab_cursor_x = 320;
int g_sab_cursor_y = 240;

static bool g_key_down[256];
static bool g_key_pressed[256];
static uint32_t g_mouse_buttons;

/* ── SDL scancode → Windows virtual key and set-1 scan code ────────────── */
static const uint8_t g_sc_to_vk[SDL_SCANCODE_COUNT] = {
    [SDL_SCANCODE_A] = 'A', [SDL_SCANCODE_B] = 'B', [SDL_SCANCODE_C] = 'C',
    [SDL_SCANCODE_D] = 'D', [SDL_SCANCODE_E] = 'E', [SDL_SCANCODE_F] = 'F',
    [SDL_SCANCODE_G] = 'G', [SDL_SCANCODE_H] = 'H', [SDL_SCANCODE_I] = 'I',
    [SDL_SCANCODE_J] = 'J', [SDL_SCANCODE_K] = 'K', [SDL_SCANCODE_L] = 'L',
    [SDL_SCANCODE_M] = 'M', [SDL_SCANCODE_N] = 'N', [SDL_SCANCODE_O] = 'O',
    [SDL_SCANCODE_P] = 'P', [SDL_SCANCODE_Q] = 'Q', [SDL_SCANCODE_R] = 'R',
    [SDL_SCANCODE_S] = 'S', [SDL_SCANCODE_T] = 'T', [SDL_SCANCODE_U] = 'U',
    [SDL_SCANCODE_V] = 'V', [SDL_SCANCODE_W] = 'W', [SDL_SCANCODE_X] = 'X',
    [SDL_SCANCODE_Y] = 'Y', [SDL_SCANCODE_Z] = 'Z',
    [SDL_SCANCODE_1] = '1', [SDL_SCANCODE_2] = '2', [SDL_SCANCODE_3] = '3',
    [SDL_SCANCODE_4] = '4', [SDL_SCANCODE_5] = '5', [SDL_SCANCODE_6] = '6',
    [SDL_SCANCODE_7] = '7', [SDL_SCANCODE_8] = '8', [SDL_SCANCODE_9] = '9',
    [SDL_SCANCODE_0] = '0',
    [SDL_SCANCODE_RETURN] = VK_RETURN,
    [SDL_SCANCODE_ESCAPE] = VK_ESCAPE,
    [SDL_SCANCODE_BACKSPACE] = VK_BACK,
    [SDL_SCANCODE_TAB] = VK_TAB,
    [SDL_SCANCODE_SPACE] = VK_SPACE,
    [SDL_SCANCODE_MINUS] = VK_OEM_MINUS,
    [SDL_SCANCODE_EQUALS] = VK_OEM_PLUS,
    [SDL_SCANCODE_LEFTBRACKET] = VK_OEM_4,
    [SDL_SCANCODE_RIGHTBRACKET] = VK_OEM_6,
    [SDL_SCANCODE_BACKSLASH] = VK_OEM_5,
    [SDL_SCANCODE_SEMICOLON] = VK_OEM_1,
    [SDL_SCANCODE_APOSTROPHE] = VK_OEM_7,
    [SDL_SCANCODE_GRAVE] = VK_OEM_3,
    [SDL_SCANCODE_COMMA] = VK_OEM_COMMA,
    [SDL_SCANCODE_PERIOD] = VK_OEM_PERIOD,
    [SDL_SCANCODE_SLASH] = VK_OEM_2,
    [SDL_SCANCODE_CAPSLOCK] = VK_CAPITAL,
    [SDL_SCANCODE_F1] = VK_F1, [SDL_SCANCODE_F2] = 0x71,
    [SDL_SCANCODE_F3] = 0x72, [SDL_SCANCODE_F4] = 0x73,
    [SDL_SCANCODE_F5] = 0x74, [SDL_SCANCODE_F6] = 0x75,
    [SDL_SCANCODE_F7] = 0x76, [SDL_SCANCODE_F8] = 0x77,
    [SDL_SCANCODE_F9] = 0x78, [SDL_SCANCODE_F10] = 0x79,
    [SDL_SCANCODE_F11] = 0x7A, [SDL_SCANCODE_F12] = VK_F12,
    [SDL_SCANCODE_PRINTSCREEN] = VK_SNAPSHOT,
    [SDL_SCANCODE_SCROLLLOCK] = VK_SCROLL,
    [SDL_SCANCODE_PAUSE] = VK_PAUSE,
    [SDL_SCANCODE_INSERT] = VK_INSERT,
    [SDL_SCANCODE_HOME] = VK_HOME,
    [SDL_SCANCODE_PAGEUP] = VK_PRIOR,
    [SDL_SCANCODE_DELETE] = VK_DELETE,
    [SDL_SCANCODE_END] = VK_END,
    [SDL_SCANCODE_PAGEDOWN] = VK_NEXT,
    [SDL_SCANCODE_RIGHT] = VK_RIGHT,
    [SDL_SCANCODE_LEFT] = VK_LEFT,
    [SDL_SCANCODE_DOWN] = VK_DOWN,
    [SDL_SCANCODE_UP] = VK_UP,
    [SDL_SCANCODE_NUMLOCKCLEAR] = VK_NUMLOCK,
    [SDL_SCANCODE_KP_DIVIDE] = VK_DIVIDE,
    [SDL_SCANCODE_KP_MULTIPLY] = VK_MULTIPLY,
    [SDL_SCANCODE_KP_MINUS] = VK_SUBTRACT,
    [SDL_SCANCODE_KP_PLUS] = VK_ADD,
    [SDL_SCANCODE_KP_ENTER] = VK_RETURN,
    [SDL_SCANCODE_KP_1] = VK_NUMPAD0 + 1,
    [SDL_SCANCODE_KP_2] = VK_NUMPAD0 + 2,
    [SDL_SCANCODE_KP_3] = VK_NUMPAD0 + 3,
    [SDL_SCANCODE_KP_4] = VK_NUMPAD0 + 4,
    [SDL_SCANCODE_KP_5] = VK_NUMPAD0 + 5,
    [SDL_SCANCODE_KP_6] = VK_NUMPAD0 + 6,
    [SDL_SCANCODE_KP_7] = VK_NUMPAD0 + 7,
    [SDL_SCANCODE_KP_8] = VK_NUMPAD0 + 8,
    [SDL_SCANCODE_KP_9] = VK_NUMPAD0 + 9,
    [SDL_SCANCODE_KP_0] = VK_NUMPAD0,
    [SDL_SCANCODE_KP_PERIOD] = VK_DECIMAL,
    [SDL_SCANCODE_LCTRL] = VK_LCONTROL,
    [SDL_SCANCODE_RCTRL] = VK_RCONTROL,
    [SDL_SCANCODE_LSHIFT] = VK_LSHIFT,
    [SDL_SCANCODE_RSHIFT] = VK_RSHIFT,
    [SDL_SCANCODE_LALT] = VK_LMENU,
    [SDL_SCANCODE_RALT] = VK_RMENU,
    [SDL_SCANCODE_LGUI] = VK_LWIN,
    [SDL_SCANCODE_RGUI] = VK_RWIN,
    [SDL_SCANCODE_APPLICATION] = VK_APPS,
};

static const uint8_t g_sc_to_set1[SDL_SCANCODE_COUNT] = {
    [SDL_SCANCODE_ESCAPE] = 0x01,
    [SDL_SCANCODE_1] = 0x02, [SDL_SCANCODE_2] = 0x03, [SDL_SCANCODE_3] = 0x04,
    [SDL_SCANCODE_4] = 0x05, [SDL_SCANCODE_5] = 0x06, [SDL_SCANCODE_6] = 0x07,
    [SDL_SCANCODE_7] = 0x08, [SDL_SCANCODE_8] = 0x09, [SDL_SCANCODE_9] = 0x0A,
    [SDL_SCANCODE_0] = 0x0B, [SDL_SCANCODE_MINUS] = 0x0C,
    [SDL_SCANCODE_EQUALS] = 0x0D, [SDL_SCANCODE_BACKSPACE] = 0x0E,
    [SDL_SCANCODE_TAB] = 0x0F,
    [SDL_SCANCODE_Q] = 0x10, [SDL_SCANCODE_W] = 0x11, [SDL_SCANCODE_E] = 0x12,
    [SDL_SCANCODE_R] = 0x13, [SDL_SCANCODE_T] = 0x14, [SDL_SCANCODE_Y] = 0x15,
    [SDL_SCANCODE_U] = 0x16, [SDL_SCANCODE_I] = 0x17, [SDL_SCANCODE_O] = 0x18,
    [SDL_SCANCODE_P] = 0x19, [SDL_SCANCODE_LEFTBRACKET] = 0x1A,
    [SDL_SCANCODE_RIGHTBRACKET] = 0x1B, [SDL_SCANCODE_RETURN] = 0x1C,
    [SDL_SCANCODE_LCTRL] = 0x1D,
    [SDL_SCANCODE_A] = 0x1E, [SDL_SCANCODE_S] = 0x1F, [SDL_SCANCODE_D] = 0x20,
    [SDL_SCANCODE_F] = 0x21, [SDL_SCANCODE_G] = 0x22, [SDL_SCANCODE_H] = 0x23,
    [SDL_SCANCODE_J] = 0x24, [SDL_SCANCODE_K] = 0x25, [SDL_SCANCODE_L] = 0x26,
    [SDL_SCANCODE_SEMICOLON] = 0x27, [SDL_SCANCODE_APOSTROPHE] = 0x28,
    [SDL_SCANCODE_GRAVE] = 0x29, [SDL_SCANCODE_LSHIFT] = 0x2A,
    [SDL_SCANCODE_BACKSLASH] = 0x2B,
    [SDL_SCANCODE_Z] = 0x2C, [SDL_SCANCODE_X] = 0x2D, [SDL_SCANCODE_C] = 0x2E,
    [SDL_SCANCODE_V] = 0x2F, [SDL_SCANCODE_B] = 0x30, [SDL_SCANCODE_N] = 0x31,
    [SDL_SCANCODE_M] = 0x32, [SDL_SCANCODE_COMMA] = 0x33,
    [SDL_SCANCODE_PERIOD] = 0x34, [SDL_SCANCODE_SLASH] = 0x35,
    [SDL_SCANCODE_RSHIFT] = 0x36, [SDL_SCANCODE_KP_MULTIPLY] = 0x37,
    [SDL_SCANCODE_LALT] = 0x38, [SDL_SCANCODE_SPACE] = 0x39,
    [SDL_SCANCODE_CAPSLOCK] = 0x3A,
    [SDL_SCANCODE_F1] = 0x3B, [SDL_SCANCODE_F2] = 0x3C,
    [SDL_SCANCODE_F3] = 0x3D, [SDL_SCANCODE_F4] = 0x3E,
    [SDL_SCANCODE_F5] = 0x3F, [SDL_SCANCODE_F6] = 0x40,
    [SDL_SCANCODE_F7] = 0x41, [SDL_SCANCODE_F8] = 0x42,
    [SDL_SCANCODE_F9] = 0x43, [SDL_SCANCODE_F10] = 0x44,
    [SDL_SCANCODE_NUMLOCKCLEAR] = 0x45, [SDL_SCANCODE_SCROLLLOCK] = 0x46,
    [SDL_SCANCODE_KP_7] = 0x47, [SDL_SCANCODE_KP_8] = 0x48,
    [SDL_SCANCODE_KP_9] = 0x49, [SDL_SCANCODE_KP_MINUS] = 0x4A,
    [SDL_SCANCODE_KP_4] = 0x4B, [SDL_SCANCODE_KP_5] = 0x4C,
    [SDL_SCANCODE_KP_6] = 0x4D, [SDL_SCANCODE_KP_PLUS] = 0x4E,
    [SDL_SCANCODE_KP_1] = 0x4F, [SDL_SCANCODE_KP_2] = 0x50,
    [SDL_SCANCODE_KP_3] = 0x51, [SDL_SCANCODE_KP_0] = 0x52,
    [SDL_SCANCODE_KP_PERIOD] = 0x53, [SDL_SCANCODE_F11] = 0x57,
    [SDL_SCANCODE_F12] = 0x58,
    [SDL_SCANCODE_KP_ENTER] = 0x1C, [SDL_SCANCODE_KP_DIVIDE] = 0x35,
    [SDL_SCANCODE_RCTRL] = 0x1D, [SDL_SCANCODE_RALT] = 0x38,
    [SDL_SCANCODE_UP] = 0x48, [SDL_SCANCODE_DOWN] = 0x50,
    [SDL_SCANCODE_LEFT] = 0x4B, [SDL_SCANCODE_RIGHT] = 0x4D,
    [SDL_SCANCODE_INSERT] = 0x52, [SDL_SCANCODE_DELETE] = 0x53,
    [SDL_SCANCODE_HOME] = 0x47, [SDL_SCANCODE_END] = 0x4F,
    [SDL_SCANCODE_PAGEUP] = 0x49, [SDL_SCANCODE_PAGEDOWN] = 0x51,
};

static bool g_extended_key[SDL_SCANCODE_COUNT] = {
    [SDL_SCANCODE_RCTRL] = true, [SDL_SCANCODE_RALT] = true,
    [SDL_SCANCODE_UP] = true, [SDL_SCANCODE_DOWN] = true,
    [SDL_SCANCODE_LEFT] = true, [SDL_SCANCODE_RIGHT] = true,
    [SDL_SCANCODE_INSERT] = true, [SDL_SCANCODE_DELETE] = true,
    [SDL_SCANCODE_HOME] = true, [SDL_SCANCODE_END] = true,
    [SDL_SCANCODE_PAGEUP] = true, [SDL_SCANCODE_PAGEDOWN] = true,
    [SDL_SCANCODE_KP_ENTER] = true, [SDL_SCANCODE_KP_DIVIDE] = true,
};

static uint8_t vk_to_scancode(uint32_t vk) {
  if (vk >= 'A' && vk <= 'Z') return (uint8_t)SDL_GetScancodeFromKey((SDL_Keycode)vk, NULL);
  if (vk >= '0' && vk <= '9') return (uint8_t)SDL_GetScancodeFromKey((SDL_Keycode)vk, NULL);
  switch (vk) {
    case VK_RETURN: return (uint8_t)SDL_SCANCODE_RETURN;
    case VK_ESCAPE: return (uint8_t)SDL_SCANCODE_ESCAPE;
    case VK_BACK: return (uint8_t)SDL_SCANCODE_BACKSPACE;
    case VK_TAB: return (uint8_t)SDL_SCANCODE_TAB;
    case VK_SPACE: return (uint8_t)SDL_SCANCODE_SPACE;
    case VK_SHIFT: return (uint8_t)SDL_SCANCODE_LSHIFT;
    case VK_CONTROL: return (uint8_t)SDL_SCANCODE_LCTRL;
    case VK_MENU: return (uint8_t)SDL_SCANCODE_LALT;
    case VK_LSHIFT: return (uint8_t)SDL_SCANCODE_LSHIFT;
    case VK_RSHIFT: return (uint8_t)SDL_SCANCODE_RSHIFT;
    case VK_LCONTROL: return (uint8_t)SDL_SCANCODE_LCTRL;
    case VK_RCONTROL: return (uint8_t)SDL_SCANCODE_RCTRL;
    case VK_LMENU: return (uint8_t)SDL_SCANCODE_LALT;
    case VK_RMENU: return (uint8_t)SDL_SCANCODE_RALT;
    case VK_LEFT: return (uint8_t)SDL_SCANCODE_LEFT;
    case VK_RIGHT: return (uint8_t)SDL_SCANCODE_RIGHT;
    case VK_UP: return (uint8_t)SDL_SCANCODE_UP;
    case VK_DOWN: return (uint8_t)SDL_SCANCODE_DOWN;
    case VK_HOME: return (uint8_t)SDL_SCANCODE_HOME;
    case VK_END: return (uint8_t)SDL_SCANCODE_END;
    case VK_PRIOR: return (uint8_t)SDL_SCANCODE_PAGEUP;
    case VK_NEXT: return (uint8_t)SDL_SCANCODE_PAGEDOWN;
    case VK_INSERT: return (uint8_t)SDL_SCANCODE_INSERT;
    case VK_DELETE: return (uint8_t)SDL_SCANCODE_DELETE;
    case VK_OEM_MINUS: return (uint8_t)SDL_SCANCODE_MINUS;
    case VK_OEM_PLUS: return (uint8_t)SDL_SCANCODE_EQUALS;
    case VK_OEM_COMMA: return (uint8_t)SDL_SCANCODE_COMMA;
    case VK_OEM_PERIOD: return (uint8_t)SDL_SCANCODE_PERIOD;
    case VK_OEM_1: return (uint8_t)SDL_SCANCODE_SEMICOLON;
    case VK_OEM_2: return (uint8_t)SDL_SCANCODE_SLASH;
    case VK_OEM_3: return (uint8_t)SDL_SCANCODE_GRAVE;
    case VK_OEM_4: return (uint8_t)SDL_SCANCODE_LEFTBRACKET;
    case VK_OEM_5: return (uint8_t)SDL_SCANCODE_BACKSLASH;
    case VK_OEM_6: return (uint8_t)SDL_SCANCODE_RIGHTBRACKET;
    case VK_OEM_7: return (uint8_t)SDL_SCANCODE_APOSTROPHE;
    case VK_NUMPAD0: return (uint8_t)SDL_SCANCODE_KP_0;
    case VK_NUMPAD1: return (uint8_t)SDL_SCANCODE_KP_1;
    case VK_NUMPAD2: return (uint8_t)SDL_SCANCODE_KP_2;
    case VK_NUMPAD3: return (uint8_t)SDL_SCANCODE_KP_3;
    case VK_NUMPAD4: return (uint8_t)SDL_SCANCODE_KP_4;
    case VK_NUMPAD5: return (uint8_t)SDL_SCANCODE_KP_5;
    case VK_NUMPAD6: return (uint8_t)SDL_SCANCODE_KP_6;
    case VK_NUMPAD7: return (uint8_t)SDL_SCANCODE_KP_7;
    case VK_NUMPAD8: return (uint8_t)SDL_SCANCODE_KP_8;
    case VK_NUMPAD9: return (uint8_t)SDL_SCANCODE_KP_9;
    case VK_MULTIPLY: return (uint8_t)SDL_SCANCODE_KP_MULTIPLY;
    case VK_DIVIDE: return (uint8_t)SDL_SCANCODE_KP_DIVIDE;
    case VK_ADD: return (uint8_t)SDL_SCANCODE_KP_PLUS;
    case VK_SUBTRACT: return (uint8_t)SDL_SCANCODE_KP_MINUS;
    case VK_DECIMAL: return (uint8_t)SDL_SCANCODE_KP_PERIOD;
    default:
      if (vk >= VK_F1 && vk <= VK_F12) {
        return (uint8_t)SDL_GetScancodeFromKey((SDL_Keycode)(SDLK_F1 + (vk - VK_F1)), NULL);
      }
      return 0;
  }
}

/* ── Queue primitives ──────────────────────────────────────────────────── */
void sab_queue_clear(void) {
  g_queue_count = 0;
  g_sab_quit_pending = false;
}

void sab_queue_message(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam,
                       uint16_t ch) {
  if (g_queue_count == SAB_MAX_QUEUED_MSGS) {
    memmove(&g_queue[0], &g_queue[1], sizeof(g_queue[0]) * (SAB_MAX_QUEUED_MSGS - 1));
    --g_queue_count;
  }
  struct queued_msg* e = &g_queue[g_queue_count++];
  memset(e, 0, sizeof(*e));
  e->msg.hwnd = hwnd;
  e->msg.message = msg;
  e->msg.wParam = wparam;
  e->msg.lParam = lparam;
  e->msg.time = (uint32_t)SDL_GetTicks();
  e->msg.pt.x = g_sab_cursor_x;
  e->msg.pt.y = g_sab_cursor_y;
  e->ch = ch;
}

/* gfx.h: lets other modules post window messages (PostMessageA semantics). */
void sab_post_guest_message(uint32_t hwnd, uint32_t msg, uint32_t wparam, uint32_t lparam) {
  sab_queue_message(hwnd ? hwnd : sab_main_hwnd(), msg, wparam, lparam, 0);
}

static bool message_matches(const MSG* m, uint32_t hwnd, uint32_t min, uint32_t max) {
  if (hwnd) {
    if (m->hwnd != hwnd) return false;
  } else if (m->message == WM_QUIT) {
    return true; /* thread message, visible to PeekMessage(msg, NULL, ...) */
  }
  if (min || max) {
    if (m->message < min || m->message > max) return false;
  }
  return true;
}

/* ── Event translation ─────────────────────────────────────────────────── */
static void update_mouse_buttons(void) {
  g_mouse_buttons = 0;
  SDL_MouseButtonFlags b = SDL_GetMouseState(NULL, NULL);
  if (b & SDL_BUTTON_LMASK) g_mouse_buttons |= MK_LBUTTON;
  if (b & SDL_BUTTON_RMASK) g_mouse_buttons |= MK_RBUTTON;
  if (b & SDL_BUTTON_MMASK) g_mouse_buttons |= MK_MBUTTON;
  if (b & SDL_BUTTON_X1MASK) g_mouse_buttons |= MK_XBUTTON1;
  if (b & SDL_BUTTON_X2MASK) g_mouse_buttons |= MK_XBUTTON2;
  SDL_Keymod mod = SDL_GetModState();
  if (mod & SDL_KMOD_SHIFT) g_mouse_buttons |= MK_SHIFT;
  if (mod & SDL_KMOD_CTRL) g_mouse_buttons |= MK_CONTROL;
}

static void post_to_main(uint32_t msg, uint32_t wparam, uint32_t lparam) {
  if (g_sab_main_hwnd) sab_queue_message(g_sab_main_hwnd, msg, wparam, lparam, 0);
}

static void translate_key(const SDL_KeyboardEvent* k, bool down) {
  uint32_t hwnd = g_sab_main_hwnd;
  if (!hwnd) return;
  uint32_t vk = 0;
  if (k->scancode > 0 && k->scancode < SDL_SCANCODE_COUNT) vk = g_sc_to_vk[k->scancode];
  if (!vk && k->key >= 0x20 && k->key < 0x7F) vk = (uint32_t)k->key;
  if (!vk) {
    /* SDL keycodes for punctuation map through their US scan codes. */
    SDL_Scancode sc = SDL_GetScancodeFromKey(k->key, NULL);
    if (sc > 0 && sc < SDL_SCANCODE_COUNT) vk = g_sc_to_vk[sc];
  }
  if (!vk) return;

  bool alt = (k->mod & SDL_KMOD_ALT) != 0;
  bool extended = k->scancode < SDL_SCANCODE_COUNT ? g_extended_key[k->scancode] : false;
  uint32_t sc1 = k->scancode < SDL_SCANCODE_COUNT ? g_sc_to_set1[k->scancode] : 0;

  uint32_t lp = 1 | (sc1 << 16);
  if (extended) lp |= 1u << 24;
  if (alt) lp |= 1u << 29;
  if (k->repeat) lp |= 1u << 30;

  uint16_t ch = 0;
  if (down) {
    if (!k->repeat) {
      g_key_down[vk & 0xFF] = true;
      g_key_pressed[vk & 0xFF] = true;
    }
    /* TranslateMessage turns this into WM_CHAR; compute the character now
     * so layout/modifier state is the one from the originating event. */
    if (!alt && !(k->mod & SDL_KMOD_CTRL)) {
      SDL_Keymod mod = k->mod & ~(SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI);
      SDL_Keycode kc = SDL_GetKeyFromScancode(k->scancode, mod, false);
      if (k->mod & SDL_KMOD_CAPS) {
        if (kc >= 'a' && kc <= 'z') kc -= 32;
        else if (kc >= 'A' && kc <= 'Z') kc += 32;
      }
      if (kc == SDLK_RETURN || kc == SDLK_KP_ENTER) {
        ch = '\r';
      } else if (kc == SDLK_BACKSPACE) {
        ch = '\b';
      } else if (kc == SDLK_TAB) {
        ch = '\t';
      } else if (kc == SDLK_ESCAPE) {
        ch = 27;
      } else if (kc >= 0x20 && kc <= 0xFFFF) {
        ch = (uint16_t)kc;
      }
    }
  } else {
    g_key_down[vk & 0xFF] = false;
    lp |= (1u << 30) | (1u << 31);
  }

  uint32_t msg = alt ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP)
                     : (down ? WM_KEYDOWN : WM_KEYUP);
  sab_queue_message(hwnd, msg, vk, lp, ch);
}

static void translate_mouse_button(const SDL_MouseButtonEvent* b, bool down) {
  if (!g_sab_main_hwnd) return;
  int lx, ly;
  sab_window_to_logical(b->x, b->y, &lx, &ly);
  g_sab_cursor_x = lx;
  g_sab_cursor_y = ly;
  update_mouse_buttons();

  uint32_t msg = 0;
  switch (b->button) {
    case SDL_BUTTON_LEFT:
      msg = down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
      break;
    case SDL_BUTTON_RIGHT:
      msg = down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
      break;
    case SDL_BUTTON_MIDDLE:
      msg = down ? WM_MBUTTONDOWN : WM_MBUTTONUP;
      break;
    case SDL_BUTTON_X1:
      msg = down ? WM_XBUTTONDOWN : WM_XBUTTONUP;
      break;
    default:
      return;
  }
  uint32_t lparam = ((uint32_t)(uint16_t)ly << 16) | (uint16_t)lx;
  uint32_t wparam = g_mouse_buttons;
  if (b->button == SDL_BUTTON_X1) wparam |= 1u << 16;

  if (down && b->button <= SDL_BUTTON_MIDDLE) {
    int idx = b->button - 1;
    uint32_t now = (uint32_t)SDL_GetTicks();
    if (now <= g_next_click_time[idx] && g_next_click_count[idx] == 1) {
      g_next_click_count[idx] = 0;
      msg += 2; /* WM_LBUTTONDBLCLK is WM_LBUTTONDOWN + 2 */
    } else {
      g_next_click_time[idx] = now + 500;
      g_next_click_count[idx] = 1;
    }
  }
  sab_queue_message(g_sab_main_hwnd, msg, wparam, lparam, 0);
}

static void translate_mouse_motion(const SDL_MouseMotionEvent* m) {
  if (!g_sab_main_hwnd) return;
  int lx, ly;
  sab_window_to_logical(m->x, m->y, &lx, &ly);
  g_sab_cursor_x = lx;
  g_sab_cursor_y = ly;
  update_mouse_buttons();
  uint32_t lparam = ((uint32_t)(uint16_t)ly << 16) | (uint16_t)lx;
  sab_queue_message(g_sab_main_hwnd, WM_MOUSEMOVE, g_mouse_buttons, lparam, 0);
}

static void translate_wheel(const SDL_MouseWheelEvent* w) {
  if (!g_sab_main_hwnd) return;
  int lx, ly;
  sab_window_to_logical(w->mouse_x, w->mouse_y, &lx, &ly);
  update_mouse_buttons();
  uint32_t lparam = ((uint32_t)(uint16_t)ly << 16) | (uint16_t)lx;
  if (w->y != 0.0f) {
    int32_t delta = (int32_t)(w->y * 120.0f);
    uint32_t wparam = ((uint32_t)(uint16_t)delta << 16) | g_mouse_buttons;
    sab_queue_message(g_sab_main_hwnd, WM_MOUSEWHEEL, wparam, lparam, 0);
  }
  if (w->x != 0.0f) {
    int32_t delta = (int32_t)(w->x * 120.0f);
    uint32_t wparam = ((uint32_t)(uint16_t)delta << 16) | g_mouse_buttons;
    sab_queue_message(g_sab_main_hwnd, WM_MOUSEHWHEEL, wparam, lparam, 0);
  }
}

static void translate_window_event(const SDL_WindowEvent* wev) {
  if (!g_sab_main_hwnd) return;
  if (wev->windowID != SDL_GetWindowID(g_sab_sdl_window)) return;
  switch (wev->type) {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      post_to_main(WM_CLOSE, 0, 0);
      break;
    case SDL_EVENT_WINDOW_RESIZED: {
      uint32_t lp = ((uint32_t)(uint16_t)480 << 16) | 640;
      post_to_main(WM_SIZE, SIZE_RESTORED, lp);
      break;
    }
    case SDL_EVENT_WINDOW_MINIMIZED:
      post_to_main(WM_SIZE, SIZE_MINIMIZED, 0);
      break;
    case SDL_EVENT_WINDOW_MAXIMIZED:
      post_to_main(WM_SIZE, SIZE_MAXIMIZED, ((uint32_t)480 << 16) | 640);
      break;
    case SDL_EVENT_WINDOW_RESTORED:
      post_to_main(WM_SIZE, SIZE_RESTORED, ((uint32_t)480 << 16) | 640);
      break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: {
      if (g_focus_lost) {
        g_focus_lost = false;
      }
      post_to_main(WM_ACTIVATEAPP, 1, 0);
      post_to_main(WM_ACTIVATE, WA_ACTIVE, 0);
      post_to_main(WM_SETFOCUS, 0, 0);
      g_sab_focus_hwnd = g_sab_main_hwnd;
      break;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST: {
      g_focus_lost = true;
      post_to_main(WM_ACTIVATE, WA_INACTIVE, 0);
      post_to_main(WM_KILLFOCUS, 0, 0);
      post_to_main(WM_ACTIVATEAPP, 0, 0);
      g_sab_focus_hwnd = 0;
      break;
    }
    case SDL_EVENT_WINDOW_SHOWN:
      post_to_main(WM_SHOWWINDOW, 1, 0);
      break;
    case SDL_EVENT_WINDOW_HIDDEN:
      post_to_main(WM_SHOWWINDOW, 0, 0);
      break;
    default:
      break;
  }
}

static void translate_event(const SDL_Event* e) {
  switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
      translate_key(&e->key, e->type == SDL_EVENT_KEY_DOWN);
      break;
    case SDL_EVENT_MOUSE_MOTION:
      translate_mouse_motion(&e->motion);
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      translate_mouse_button(&e->button, true);
      break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
      translate_mouse_button(&e->button, false);
      break;
    case SDL_EVENT_MOUSE_WHEEL:
      translate_wheel(&e->wheel);
      break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_HIDDEN:
      translate_window_event(&e->window);
      break;
    case SDL_EVENT_QUIT:
      post_to_main(WM_CLOSE, 0, 0);
      break;
    default:
      break;
  }
}

void sab_user32_inject_event(const SDL_Event* event) {
  if (event) translate_event(event);
}

/* Alt+Enter is a host-side fullscreen toggle and never reaches the game. */
static bool is_fullscreen_toggle(const SDL_Event* e) {
  return (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP) &&
         e->key.key == SDLK_RETURN && (e->key.mod & SDL_KMOD_ALT) != 0 &&
         g_sab_sdl_window != NULL;
}

void sab_pump_events(void) {
  if (g_pumping) return;
  if (!SDL_WasInit(SDL_INIT_VIDEO)) return;
  g_pumping = true;
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    if (is_fullscreen_toggle(&e)) {
      if (e.type == SDL_EVENT_KEY_DOWN) {
        bool fs = (SDL_GetWindowFlags(g_sab_sdl_window) & SDL_WINDOW_FULLSCREEN) != 0;
        SDL_SetWindowFullscreen(g_sab_sdl_window, !fs);
      }
      continue;
    }
    sab_input_handle_event(&e);
    translate_event(&e);
  }
  g_pumping = false;
}

/* ── USER32 message APIs ───────────────────────────────────────────────── */
static void api_peek_message(void) {
  uint32_t msg_va = ARG(0);
  uint32_t hwnd = ARG(1);
  uint32_t min = ARG(2);
  uint32_t max = ARG(3);
  uint32_t remove = ARG(4);

  sab_pump_events();

  for (int i = 0; i < g_queue_count; ++i) {
    MSG* m = &g_queue[i].msg;
    if (!message_matches(m, hwnd, min, max)) continue;

    if (msg_va) memcpy(SAB_G2H(msg_va), m, sizeof(MSG));
    g_sab_last_peek_valid = true;
    g_sab_last_peek_hwnd = m->hwnd;
    g_sab_last_peek_msg = m->message;
    g_sab_last_peek_wparam = m->wParam;
    g_sab_last_peek_lparam = m->lParam;
    g_sab_last_peek_char = g_queue[i].ch;

    if (remove & PM_REMOVE) {
      if (i + 1 < g_queue_count) {
        memmove(&g_queue[i], &g_queue[i + 1],
                sizeof(g_queue[0]) * (size_t)(g_queue_count - i - 1));
      }
      --g_queue_count;
    }
    g_eax = 1;
    return;
  }
  g_eax = 0;
}

static void api_translate_message(void) {
  uint32_t msg_va = ARG(0);
  g_eax = 0;
  if (!msg_va) return;
  MSG* m = SAB_G2H(msg_va);
  if (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN) return;

  uint16_t ch = 0;
  if (g_sab_last_peek_valid && g_sab_last_peek_hwnd == m->hwnd &&
      g_sab_last_peek_msg == m->message && g_sab_last_peek_wparam == m->wParam &&
      g_sab_last_peek_lparam == m->lParam) {
    ch = g_sab_last_peek_char;
  }
  g_sab_last_peek_valid = false;

  if (!ch) {
    /* Fallback for a message that did not come from PeekMessage: derive the
     * character from the current keyboard layout and modifier state. */
    SDL_Scancode sc = vk_to_scancode(m->wParam);
    if (!sc) return;
    SDL_Keymod mod = SDL_GetModState() & ~(SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI);
    SDL_Keycode kc = SDL_GetKeyFromScancode(sc, mod, false);
    if (mod & SDL_KMOD_CAPS) {
      if (kc >= 'a' && kc <= 'z') kc -= 32;
      else if (kc >= 'A' && kc <= 'Z') kc += 32;
    }
    if (kc >= 0x20 && kc <= 0xFFFF) ch = (uint16_t)kc;
    else if (kc == SDLK_RETURN) ch = '\r';
    else if (kc == SDLK_BACKSPACE) ch = '\b';
    else if (kc == SDLK_TAB) ch = '\t';
    else if (kc == SDLK_ESCAPE) ch = 27;
  }
  if (!ch) return;
  uint32_t msg = m->message == WM_SYSKEYDOWN ? WM_SYSCHAR : WM_CHAR;
  sab_queue_message(m->hwnd, msg, ch, m->lParam, 0);
  g_eax = 1;
}

static void api_dispatch_message(void) {
  uint32_t msg_va = ARG(0);
  g_eax = 0;
  if (!msg_va) return;
  MSG* m = SAB_G2H(msg_va);
  if (!m->hwnd) return;
  g_eax = sab_send_message(m->hwnd, m->message, m->wParam, m->lParam);
}

static void api_post_quit_message(void) {
  g_sab_quit_pending = true;
  sab_queue_message(0, WM_QUIT, ARG(0), 0, 0);
  g_eax = 0;
}

static void api_get_async_key_state(void) {
  uint32_t vk = ARG(0) & 0xFF;
  bool down = g_key_down[vk];
  bool pressed = g_key_pressed[vk];
  g_key_pressed[vk] = false;
  /* Windows accepts the generic modifier VKs as well as the left/right
   * specific ones. */
  if (vk == VK_SHIFT) {
    down = g_key_down[VK_LSHIFT] || g_key_down[VK_RSHIFT];
    pressed = g_key_pressed[VK_LSHIFT] || g_key_pressed[VK_RSHIFT];
    g_key_pressed[VK_LSHIFT] = g_key_pressed[VK_RSHIFT] = false;
  } else if (vk == VK_CONTROL) {
    down = g_key_down[VK_LCONTROL] || g_key_down[VK_RCONTROL];
    pressed = g_key_pressed[VK_LCONTROL] || g_key_pressed[VK_RCONTROL];
    g_key_pressed[VK_LCONTROL] = g_key_pressed[VK_RCONTROL] = false;
  } else if (vk == VK_MENU) {
    down = g_key_down[VK_LMENU] || g_key_down[VK_RMENU];
    pressed = g_key_pressed[VK_LMENU] || g_key_pressed[VK_RMENU];
    g_key_pressed[VK_LMENU] = g_key_pressed[VK_RMENU] = false;
  }
  if (!down && vk < 7) {
    update_mouse_buttons();
    if ((vk == VK_LBUTTON && (g_mouse_buttons & MK_LBUTTON)) ||
        (vk == VK_RBUTTON && (g_mouse_buttons & MK_RBUTTON)) ||
        (vk == VK_MBUTTON && (g_mouse_buttons & MK_MBUTTON))) {
      down = true;
    }
  }
  if (!down) {
    /* Fall back to SDL's live state when no event has been pumped yet. */
    int numkeys = 0;
    const bool* keys = SDL_GetKeyboardState(&numkeys);
    if (keys) {
      uint8_t sc = vk_to_scancode(vk);
      if (sc && sc < numkeys && keys[sc]) down = true;
      if (vk == VK_SHIFT && ((SDL_SCANCODE_RSHIFT < numkeys && keys[SDL_SCANCODE_RSHIFT]) ||
                             (SDL_SCANCODE_LSHIFT < numkeys && keys[SDL_SCANCODE_LSHIFT]))) {
        down = true;
      } else if (vk == VK_CONTROL &&
                 ((SDL_SCANCODE_RCTRL < numkeys && keys[SDL_SCANCODE_RCTRL]) ||
                  (SDL_SCANCODE_LCTRL < numkeys && keys[SDL_SCANCODE_LCTRL]))) {
        down = true;
      } else if (vk == VK_MENU &&
                 ((SDL_SCANCODE_RALT < numkeys && keys[SDL_SCANCODE_RALT]) ||
                  (SDL_SCANCODE_LALT < numkeys && keys[SDL_SCANCODE_LALT]))) {
        down = true;
      }
    }
  }
  uint32_t result = (down ? 0x8000u : 0u) | (pressed ? 1u : 0u);
  g_eax = result & 0xFFFF;
}

static void api_get_cursor_pos(void) {
  uint32_t pt_va = ARG(0);
  if (pt_va) {
    sab_wr32(pt_va, (uint32_t)g_sab_cursor_x);
    sab_wr32(pt_va + 4, (uint32_t)g_sab_cursor_y);
  }
  g_eax = 1;
}

static void api_set_cursor_pos(void) {
  int x = (int32_t)ARG(0);
  int y = (int32_t)ARG(1);
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x > 639) x = 639;
  if (y > 479) y = 479;
  g_sab_cursor_x = x;
  g_sab_cursor_y = y;
  if (g_sab_sdl_window) {
    float wx, wy;
    sab_logical_to_window((float)x + 0.5f, (float)y + 0.5f, &wx, &wy);
    SDL_WarpMouseInWindow(g_sab_sdl_window, wx, wy);
  }
  g_eax = 1;
}

static void api_set_focus(void) {
  uint32_t hwnd = ARG(0);
  uint32_t previous = g_sab_focus_hwnd;
  if (hwnd && !sab_window_from_hwnd(hwnd)) {
    g_eax = 0;
    return;
  }
  if (previous == hwnd) {
    g_eax = previous;
    return;
  }
  if (previous) sab_send_message(previous, WM_KILLFOCUS, hwnd, 0);
  g_sab_focus_hwnd = hwnd;
  if (hwnd) {
    if (g_sab_sdl_window) SDL_RaiseWindow(g_sab_sdl_window);
    sab_send_message(hwnd, WM_SETFOCUS, previous, 0);
  }
  g_eax = previous;
}

static void api_set_foreground_window(void) {
  uint32_t hwnd = ARG(0);
  if (hwnd && g_sab_sdl_window) SDL_RaiseWindow(g_sab_sdl_window);
  g_eax = 1;
}

static void api_show_cursor(void) {
  static int counter;
  counter += ARG(0) ? 1 : -1;
  if (counter < 0) SDL_HideCursor();
  else SDL_ShowCursor();
  g_eax = (uint32_t)counter;
}

static void api_get_desktop_window(void) { g_eax = HWND_DESKTOP; }

/* Exports are registered in user32.c; this list is shared with it. */
const struct sab_export g_sab_user32_queue_exports[] = {
    {"USER32.DLL", "PeekMessageA", 0, api_peek_message, 20},
    {"USER32.DLL", "TranslateMessage", 0, api_translate_message, 4},
    {"USER32.DLL", "DispatchMessageA", 0, api_dispatch_message, 4},
    {"USER32.DLL", "PostQuitMessage", 0, api_post_quit_message, 4},
    {"USER32.DLL", "GetAsyncKeyState", 0, api_get_async_key_state, 4},
    {"USER32.DLL", "GetCursorPos", 0, api_get_cursor_pos, 4},
    {"USER32.DLL", "SetCursorPos", 0, api_set_cursor_pos, 8},
    {"USER32.DLL", "SetFocus", 0, api_set_focus, 4},
    {"USER32.DLL", "SetForegroundWindow", 0, api_set_foreground_window, 4},
    {"USER32.DLL", "ShowCursor", 0, api_show_cursor, 4},
    {"USER32.DLL", "GetDesktopWindow", 0, api_get_desktop_window, 0},
};
const size_t g_sab_user32_queue_export_count =
    sizeof(g_sab_user32_queue_exports) / sizeof(g_sab_user32_queue_exports[0]);
