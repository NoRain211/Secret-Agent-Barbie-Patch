/* Global input state, the SDL event sink and synthetic-input injection.
 *
 * user32 owns the SDL event pump and calls sab_input_handle_event() for every
 * event. The game's own thread then polls the DirectInput devices, so all
 * state is guarded by one mutex even though the runtime is single-threaded
 * today.
 */
#include <math.h>
#include <pthread.h>
#include <string.h>

#include "dinput_internal.h"

struct sab_input_state g_input;
struct sab_object g_objects[SAB_MAX_OBJECTS];
struct sab_device g_devices[SAB_MAX_DEVICES];

/* Recursive because guest callbacks (EnumDevices, EnumObjects) may re-enter
 * DirectInput, for example to create the device they were just handed. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_lock_once = PTHREAD_ONCE_INIT;

static void init_lock(void) {
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&g_lock, &attr);
  pthread_mutexattr_destroy(&attr);
}

void sab_input_lock(void) {
  pthread_once(&g_lock_once, init_lock);
  pthread_mutex_lock(&g_lock);
}

void sab_input_unlock(void) { pthread_mutex_unlock(&g_lock); }

static bool g_global_init_done;

/* user32 provides the real implementation. Unit tests link against the fake
 * core only, so keep a weak fallback that reports "no window". */
__attribute__((weak)) SDL_Window* sab_main_window(void) { return NULL; }

uint32_t sab_time_ms(void) { return (uint32_t)SDL_GetTicks(); }

void sab_input_global_init(void) {
  if (g_global_init_done) return;
  g_global_init_done = true;
  memset(&g_input, 0, sizeof(g_input));
  memset(g_devices, 0, sizeof(g_devices));
  memset(g_objects, 0, sizeof(g_objects));
  g_input.sequence = 1;
  g_input.initialised = true;
}

void sab_keyboard_clear(void) {
  memset(g_input.keyboard, 0, sizeof(g_input.keyboard));
}

void sab_mouse_clear_buttons(void) { memset(g_input.mouse_buttons, 0, sizeof(g_input.mouse_buttons)); }

void sab_keyboard_set(uint32_t dik, bool down, uint32_t timestamp) {
  if (dik == 0 || dik >= SAB_MAX_SCANCODES) return;
  uint8_t value = down ? 0x80u : 0x00u;
  if (g_input.keyboard[dik] == value) return;
  g_input.keyboard[dik] = value;
  sab_keyboard_emit(dik, value, timestamp);
}

void sab_mouse_add_motion(int32_t dx, int32_t dy, uint32_t timestamp) {
  if (dx == 0 && dy == 0) return;
  sab_mouse_emit_motion(dx, dy, 0, true, false, timestamp);
}

void sab_mouse_add_wheel(int32_t dz, uint32_t timestamp) {
  if (dz == 0) return;
  sab_mouse_emit_motion(0, 0, dz, false, true, timestamp);
}

void sab_mouse_set_button(uint32_t index, bool down, uint32_t timestamp) {
  if (index >= sizeof(g_input.mouse_buttons)) return;
  uint8_t value = down ? 0x80u : 0x00u;
  if (g_input.mouse_buttons[index] == value) return;
  g_input.mouse_buttons[index] = value;
  sab_mouse_emit_button(index, down, timestamp);
}

/* SDL button numbers: 0 left, 1 middle, 2 right, 3 X1, 4 X2. DirectInput's
 * DIMOUSESTATE order is left, right, middle, X1, X2. */
static int sdl_button_to_di(uint8_t button) {
  switch (button) {
    case SDL_BUTTON_LEFT:
      return 0;
    case SDL_BUTTON_RIGHT:
      return 1;
    case SDL_BUTTON_MIDDLE:
      return 2;
    case SDL_BUTTON_X1:
      return 3;
    case SDL_BUTTON_X2:
      return 4;
    default:
      return -1;
  }
}

/* The window is scaled up from the game's logical display mode, so SDL's
 * window-pixel deltas are converted to game pixels. The remainder is carried
 * so slow movement is not lost to rounding. */
__attribute__((weak)) void sab_gfx_display_mode(uint32_t* w, uint32_t* h, uint32_t* bpp) {
  *w = *h = *bpp = 0;
}

static void add_scaled_motion(float xrel, float yrel, uint32_t now) {
  static float rx, ry;
  uint32_t lw, lh, bpp;
  int ww = 0, wh = 0;
  sab_gfx_display_mode(&lw, &lh, &bpp);
  SDL_Window* window = sab_main_window();
  if (window != NULL) SDL_GetWindowSize(window, &ww, &wh);
  static uint32_t last_lw;
  if (lw != last_lw) {
    last_lw = lw;
    sab_log("dinput: mouse scale logical %ux%u, window %dx%d", lw, lh, ww, wh);
  }
  if (lw != 0 && lh != 0 && ww > 0 && wh > 0) {
    xrel *= (float)lw / (float)ww;
    yrel *= (float)lh / (float)wh;
  }
  rx += xrel;
  ry += yrel;
  int32_t dx = (int32_t)rx, dy = (int32_t)ry;
  rx -= (float)dx;
  ry -= (float)dy;
  sab_mouse_add_motion(dx, dy, now);
}

void sab_input_handle_event(const SDL_Event* event) {
  if (event == NULL) return;
  sab_input_global_init();

  uint32_t now = sab_time_ms();
  sab_input_lock();
  switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
      if (!event->key.repeat) {
        sab_keyboard_set(sab_dik_from_scancode((uint32_t)event->key.scancode), true, now);
      }
      break;
    case SDL_EVENT_KEY_UP:
      sab_keyboard_set(sab_dik_from_scancode((uint32_t)event->key.scancode), false, now);
      break;
    case SDL_EVENT_MOUSE_MOTION:
      add_scaled_motion(event->motion.xrel, event->motion.yrel, now);
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      int index = sdl_button_to_di(event->button.button);
      if (index >= 0) {
        sab_mouse_set_button((uint32_t)index, event->type == SDL_EVENT_MOUSE_BUTTON_DOWN, now);
      }
      break;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
      int32_t delta = (int32_t)lroundf(event->wheel.y * (float)SAB_WHEEL_DELTA);
      if (event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) delta = -delta;
      sab_mouse_add_wheel(delta, now);
      break;
    }
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
    case SDL_EVENT_GAMEPAD_REMAPPED:
      sab_joystick_refresh();
      break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
      /* Exclusive DirectInput devices come back zeroed after focus loss;
       * clearing the level state keeps keys from sticking across Alt+Tab. */
      sab_keyboard_clear();
      sab_mouse_clear_buttons();
      break;
    default:
      break;
  }
  sab_input_unlock();
}

/* ── Test hooks ────────────────────────────────────────────────────────── */

void sab_dinput_test_set_pad(const struct sab_pad_state* pad, bool connected) {
  sab_input_lock();
  g_input.gamepad_overridden = true;
  if (pad != NULL) {
    g_input.pad = *pad;
  } else {
    memset(&g_input.pad, 0, sizeof(g_input.pad));
  }
  g_input.pad.connected = connected && pad != NULL;
  sab_input_unlock();
}

void sab_dinput_test_clear_pad(void) {
  sab_input_lock();
  g_input.gamepad_overridden = false;
  memset(&g_input.pad, 0, sizeof(g_input.pad));
  sab_input_unlock();
}
