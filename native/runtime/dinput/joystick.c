/* Joystick: exposes the first connected SDL3 gamepad as one DirectInput
 * joystick, following the mapping of the Windows patch's SDL3 bridge
 * (shim-dll/src/dinput_main.c): axes, triggers, POV hat, buttons and the
 * keyboard/mouse extras (A = Space, Start = Escape, B/X/right trigger =
 * left click, right stick moves the cursor).
 */
#include <math.h>
#include <string.h>

#include "dinput_internal.h"

/* ── Pure helpers (unit tested) ────────────────────────────────────────── */

int16_t sab_joy_configured_deadzone(uint32_t deadzone_pct) {
  if (deadzone_pct > 10000u) deadzone_pct = 10000u;
  return (int16_t)((deadzone_pct * 32767u) / 10000u);
}

int16_t sab_joy_apply_deadzone(int16_t value, int16_t deadzone) {
  if (deadzone < 0) deadzone = 0;
  if (deadzone >= 32767) deadzone = 32766;
  int32_t v = value;
  int32_t dz = deadzone;
  if (v > dz) return (int16_t)(((v - dz) * 32767) / (32767 - dz));
  if (v < -dz) return (int16_t)(((v + dz) * 32767) / (32767 - dz));
  return 0;
}

int32_t sab_joy_scale_axis(int32_t raw, int32_t range_min, int32_t range_max) {
  int64_t center = ((int64_t)range_min + range_max) / 2;
  int64_t half = ((int64_t)range_max - range_min) / 2;
  int64_t scaled = center + ((int64_t)raw * half) / 32767;
  if (scaled < range_min) return range_min;
  if (scaled > range_max) return range_max;
  return (int32_t)scaled;
}

int32_t sab_joy_scale_trigger(uint8_t raw, int32_t range_min, int32_t range_max) {
  return range_min + (int32_t)(((int64_t)raw * (range_max - range_min)) / 255);
}

/* DIPROP_SATURATION scales travel around the axis centre; 10000 is 100%. */
static int32_t apply_saturation(int32_t value, const struct sab_axis_config* axis) {
  if (axis->saturation >= 10000) return value;
  int64_t center = ((int64_t)axis->range_min + axis->range_max) / 2;
  int64_t scaled = center + ((int64_t)(value - center) * axis->saturation) / 10000;
  if (scaled < axis->range_min) return axis->range_min;
  if (scaled > axis->range_max) return axis->range_max;
  return (int32_t)scaled;
}

int sab_joy_cursor_pixels(float* carry, int value, float seconds) {
  if (seconds < 0.0f) seconds = 0.0f;
  *carry += (float)value * (SAB_MOUSE_PIXELS_PER_SECOND / 32767.0f) * seconds;
  int pixels = (int)*carry;
  *carry -= (float)pixels;
  return pixels;
}

/* SDL sticks are down-positive; the pad state keeps XInput's up-positive Y. */
static int16_t flip_axis(int16_t value) {
  return value == -32768 ? 32767 : (int16_t)-value;
}

/* SDL triggers run 0..32767; the pad state stores 0..255. */
static uint8_t trigger_byte(int16_t value) {
  return value <= 0 ? 0 : (uint8_t)(((int32_t)value * 255) / 32767);
}

void sab_joy_build_state(const struct sab_pad_state* pad,
                         const struct sab_axis_config axes[SAB_JOY_AXES],
                         struct sab_dijoystate* out) {
  memset(out, 0, sizeof(*out));

  uint16_t btn = pad->buttons;

  int32_t dz[SAB_JOY_AXES];
  for (int i = 0; i < SAB_JOY_AXES; ++i) {
    dz[i] = sab_joy_configured_deadzone(axes[i].deadzone);
  }

  int dpad_up = (btn & SAB_XBTN_DPAD_UP) != 0;
  int dpad_down = (btn & SAB_XBTN_DPAD_DOWN) != 0;
  int dpad_left = (btn & SAB_XBTN_DPAD_LEFT) != 0;
  int dpad_right = (btn & SAB_XBTN_DPAD_RIGHT) != 0;

  if (dpad_up || dpad_down || dpad_left || dpad_right) {
    int32_t cx = (axes[0].range_min + axes[0].range_max) / 2;
    int32_t cy = (axes[1].range_min + axes[1].range_max) / 2;
    out->lX = dpad_right ? axes[0].range_max : dpad_left ? axes[0].range_min : cx;
    out->lY = dpad_down ? axes[1].range_max : dpad_up ? axes[1].range_min : cy;
  } else {
    int16_t ls_x = sab_joy_apply_deadzone(pad->lx, (int16_t)dz[0]);
    int16_t ls_y = sab_joy_apply_deadzone(pad->ly, (int16_t)dz[1]);
    out->lX = sab_joy_scale_axis(ls_x, axes[0].range_min, axes[0].range_max);
    out->lY = sab_joy_scale_axis(-(int32_t)ls_y, axes[1].range_min, axes[1].range_max);
  }

  out->lRx = sab_joy_scale_axis(sab_joy_apply_deadzone(pad->rx, (int16_t)dz[3]),
                                axes[3].range_min, axes[3].range_max);
  out->lRy = sab_joy_scale_axis(-(int32_t)sab_joy_apply_deadzone(pad->ry, (int16_t)dz[4]),
                                axes[4].range_min, axes[4].range_max);

  uint8_t lt = pad->left_trigger > SAB_TRIGGER_DEADZONE ? pad->left_trigger : 0;
  uint8_t rt = pad->right_trigger > SAB_TRIGGER_DEADZONE ? pad->right_trigger : 0;
  out->lZ = sab_joy_scale_trigger(lt, axes[2].range_min, axes[2].range_max);
  out->lRz = sab_joy_scale_trigger(rt, axes[5].range_min, axes[5].range_max);

  out->lX = apply_saturation(out->lX, &axes[0]);
  out->lY = apply_saturation(out->lY, &axes[1]);
  out->lZ = apply_saturation(out->lZ, &axes[2]);
  out->lRx = apply_saturation(out->lRx, &axes[3]);
  out->lRy = apply_saturation(out->lRy, &axes[4]);
  out->lRz = apply_saturation(out->lRz, &axes[5]);

  if (dpad_up && dpad_right) {
    out->rgdwPOV[0] = 4500;
  } else if (dpad_right && dpad_down) {
    out->rgdwPOV[0] = 13500;
  } else if (dpad_down && dpad_left) {
    out->rgdwPOV[0] = 22500;
  } else if (dpad_left && dpad_up) {
    out->rgdwPOV[0] = 31500;
  } else if (dpad_up) {
    out->rgdwPOV[0] = 0;
  } else if (dpad_right) {
    out->rgdwPOV[0] = 9000;
  } else if (dpad_down) {
    out->rgdwPOV[0] = 18000;
  } else if (dpad_left) {
    out->rgdwPOV[0] = 27000;
  } else {
    out->rgdwPOV[0] = 0xFFFFFFFFu;
  }
  out->rgdwPOV[1] = out->rgdwPOV[2] = out->rgdwPOV[3] = 0xFFFFFFFFu;

  out->rgbButtons[0] = (btn & SAB_XBTN_A) ? 0x80 : 0;
  out->rgbButtons[1] = (btn & SAB_XBTN_B) ? 0x80 : 0;
  out->rgbButtons[2] = (btn & SAB_XBTN_X) ? 0x80 : 0;
  out->rgbButtons[3] = (btn & SAB_XBTN_Y) ? 0x80 : 0;
  out->rgbButtons[4] = (btn & SAB_XBTN_LSHOULDER) ? 0x80 : 0;
  out->rgbButtons[5] = (btn & SAB_XBTN_RSHOULDER) ? 0x80 : 0;
  out->rgbButtons[6] = (btn & SAB_XBTN_BACK) ? 0x80 : 0;
  out->rgbButtons[7] = (btn & SAB_XBTN_START) ? 0x80 : 0;
  out->rgbButtons[8] = (btn & SAB_XBTN_LTHUMB) ? 0x80 : 0;
  out->rgbButtons[9] = (btn & SAB_XBTN_RTHUMB) ? 0x80 : 0;
}

/* ── SDL3 gamepad backend ──────────────────────────────────────────────── */

static bool ensure_gamepad_subsystem(void) {
  if (g_input.gamepad_init_done) return g_input.gamepad_available;
  g_input.gamepad_init_done = true;

  /* The game has the only window and never wants pad input muted while it
   * is unfocused; the hint must be set before the subsystem starts. */
  SDL_SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
    sab_log("dinput: SDL gamepad subsystem unavailable: %s", SDL_GetError());
    g_input.gamepad_available = false;
    return false;
  }
  g_input.gamepad_available = true;
  return true;
}

static void close_gamepad(void) {
  if (g_input.gamepad != NULL) {
    SDL_CloseGamepad(g_input.gamepad);
    g_input.gamepad = NULL;
  }
}

static bool open_first_gamepad(void) {
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  for (int i = 0; ids != NULL && i < count; ++i) {
    g_input.gamepad = SDL_OpenGamepad(ids[i]);
    if (g_input.gamepad != NULL) break;
  }
  SDL_free(ids);
  if (g_input.gamepad != NULL) {
    sab_log("dinput: gamepad opened (%d connected)", count);
    return true;
  }
  return false;
}

static void read_pad(struct sab_pad_state* pad) {
  static const struct {
    SDL_GamepadButton button;
    uint16_t mask;
  } buttons[] = {
      {SDL_GAMEPAD_BUTTON_SOUTH, SAB_XBTN_A},
      {SDL_GAMEPAD_BUTTON_EAST, SAB_XBTN_B},
      {SDL_GAMEPAD_BUTTON_WEST, SAB_XBTN_X},
      {SDL_GAMEPAD_BUTTON_NORTH, SAB_XBTN_Y},
      {SDL_GAMEPAD_BUTTON_BACK, SAB_XBTN_BACK},
      {SDL_GAMEPAD_BUTTON_START, SAB_XBTN_START},
      {SDL_GAMEPAD_BUTTON_LEFT_STICK, SAB_XBTN_LTHUMB},
      {SDL_GAMEPAD_BUTTON_RIGHT_STICK, SAB_XBTN_RTHUMB},
      {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SAB_XBTN_LSHOULDER},
      {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SAB_XBTN_RSHOULDER},
      {SDL_GAMEPAD_BUTTON_DPAD_UP, SAB_XBTN_DPAD_UP},
      {SDL_GAMEPAD_BUTTON_DPAD_DOWN, SAB_XBTN_DPAD_DOWN},
      {SDL_GAMEPAD_BUTTON_DPAD_LEFT, SAB_XBTN_DPAD_LEFT},
      {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SAB_XBTN_DPAD_RIGHT},
  };

  memset(pad, 0, sizeof(*pad));
  SDL_Gamepad* gamepad = g_input.gamepad;
  for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i) {
    if (SDL_GetGamepadButton(gamepad, buttons[i].button)) {
      pad->buttons |= buttons[i].mask;
    }
  }
  pad->lx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX);
  pad->ly = flip_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));
  pad->rx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX);
  pad->ry = flip_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY));
  pad->left_trigger = trigger_byte(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
  pad->right_trigger = trigger_byte(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
  pad->connected = true;
}

void sab_joystick_refresh(void) {
  if (g_input.gamepad_overridden) return;
  if (!ensure_gamepad_subsystem()) {
    g_input.pad.connected = false;
    return;
  }

  SDL_UpdateGamepads();

  if (g_input.gamepad != NULL && SDL_GamepadConnected(g_input.gamepad)) {
    read_pad(&g_input.pad);
    return;
  }

  if (g_input.gamepad != NULL) {
    sab_log("dinput: gamepad disconnected");
    close_gamepad();
  }
  memset(&g_input.pad, 0, sizeof(g_input.pad));
  if (!open_first_gamepad()) return;
  read_pad(&g_input.pad);
}

bool sab_joystick_connected(void) {
  if (g_input.gamepad_overridden) return g_input.pad.connected;
  return g_input.pad.connected;
}

const char* sab_joystick_name(void) {
  if (g_input.gamepad != NULL) {
    const char* name = SDL_GetGamepadName(g_input.gamepad);
    if (name != NULL && name[0] != '\0') return name;
  }
  return "SDL Gamepad";
}

void sab_joystick_release(void) {
  if (g_input.synthetic_space) {
    sab_keyboard_set(0x39 /* DIK_SPACE */, false, sab_time_ms());
    g_input.synthetic_space = false;
  }
  if (g_input.synthetic_escape) {
    sab_keyboard_set(0x01 /* DIK_ESCAPE */, false, sab_time_ms());
    g_input.synthetic_escape = false;
  }
  if (g_input.synthetic_mouse_left) {
    sab_mouse_set_button(0, false, sab_time_ms());
    g_input.synthetic_mouse_left = false;
  }
  g_input.cursor_carry_x = 0.0f;
  g_input.cursor_carry_y = 0.0f;
  g_input.cursor_last_ms = 0;
}

/* Drives the patch's keyboard/mouse extras from the current pad state. */
void sab_joystick_poll_extras(void) {
  const struct sab_pad_state* pad = &g_input.pad;
  if (!pad->connected) {
    sab_joystick_release();
    return;
  }

  uint32_t now = sab_time_ms();
  float seconds = 0.0f;
  if (g_input.cursor_last_ms != 0 && now >= g_input.cursor_last_ms) {
    seconds = (float)(now - g_input.cursor_last_ms) / 1000.0f;
    if (seconds > 0.1f) seconds = 0.1f; /* no cursor jump after a stall */
  }
  g_input.cursor_last_ms = now;

  int dx = sab_joy_cursor_pixels(&g_input.cursor_carry_x,
                                 sab_joy_apply_deadzone(pad->rx, SAB_THUMB_DEADZONE),
                                 seconds);
  /* Stick up means cursor up. */
  int dy = sab_joy_cursor_pixels(&g_input.cursor_carry_y,
                                 -(int32_t)sab_joy_apply_deadzone(pad->ry, SAB_THUMB_DEADZONE),
                                 seconds);
  if (dx != 0 || dy != 0) sab_mouse_add_motion(dx, dy, now);

  bool space = (pad->buttons & SAB_XBTN_A) != 0;
  bool escape = (pad->buttons & SAB_XBTN_START) != 0;
  bool click = (pad->buttons & (SAB_XBTN_B | SAB_XBTN_X)) != 0 ||
               pad->right_trigger > 128;

  if (space != g_input.synthetic_space) {
    sab_keyboard_set(0x39 /* DIK_SPACE */, space, now);
    g_input.synthetic_space = space;
  }
  if (escape != g_input.synthetic_escape) {
    sab_keyboard_set(0x01 /* DIK_ESCAPE */, escape, now);
    g_input.synthetic_escape = escape;
  }
  if (click != g_input.synthetic_mouse_left) {
    sab_mouse_set_button(0, click, now);
    g_input.synthetic_mouse_left = click;
  }
}

/* ── State composition ─────────────────────────────────────────────────── */

static void neutral_joy_state(struct sab_device* d, struct sab_dijoystate* js) {
  memset(js, 0, sizeof(*js));
  js->lX = (d->axes[0].range_min + d->axes[0].range_max) / 2;
  js->lY = (d->axes[1].range_min + d->axes[1].range_max) / 2;
  js->lZ = (d->axes[2].range_min + d->axes[2].range_max) / 2;
  js->lRx = (d->axes[3].range_min + d->axes[3].range_max) / 2;
  js->lRy = (d->axes[4].range_min + d->axes[4].range_max) / 2;
  js->lRz = (d->axes[5].range_min + d->axes[5].range_max) / 2;
  js->rgdwPOV[0] = js->rgdwPOV[1] = js->rgdwPOV[2] = js->rgdwPOV[3] = 0xFFFFFFFFu;
}

static int32_t* joy_axis(struct sab_dijoystate* js, uint8_t kind) {
  switch (kind) {
    case SAB_FO_X:
      return &js->lX;
    case SAB_FO_Y:
      return &js->lY;
    case SAB_FO_Z:
      return &js->lZ;
    case SAB_FO_RX:
      return &js->lRx;
    case SAB_FO_RY:
      return &js->lRy;
    case SAB_FO_RZ:
      return &js->lRz;
    case SAB_FO_SLIDER0:
      return &js->rglSlider[0];
    case SAB_FO_SLIDER1:
      return &js->rglSlider[1];
    default:
      return NULL;
  }
}

void sab_joystick_fill_state(struct sab_device* d, uint8_t* out) {
  struct sab_dijoystate js;
  if (g_input.pad.connected) {
    sab_joy_build_state(&g_input.pad, d->axes, &js);
  } else {
    neutral_joy_state(d, &js);
  }

  memset(out, 0, d->fmt.size);
  for (uint32_t i = 0; i < d->fmt.count; ++i) {
    const struct sab_format_object* obj = &d->fmt.objects[i];
    if (obj->offset >= d->fmt.size) continue;

    if (obj->kind == SAB_FO_BUTTON) {
      if (obj->instance < SAB_JOY_BUTTONS) out[obj->offset] = js.rgbButtons[obj->instance];
      continue;
    }
    if (obj->kind == SAB_FO_POV) {
      uint32_t value = obj->instance < SAB_JOY_POVS ? js.rgdwPOV[obj->instance] : 0xFFFFFFFFu;
      memcpy(out + obj->offset, &value, sizeof(value));
      continue;
    }

    int32_t* axis = joy_axis(&js, obj->kind);
    if (axis == NULL) continue;

    uint32_t value = (uint32_t)*axis;
    uint32_t axis_index = (uint32_t)(obj->kind - SAB_FO_X);
    if (d->axis_mode == SAB_DIPROPAXISMODE_REL && d->prev_joy_valid && axis_index < SAB_JOY_AXES) {
      value = (uint32_t)(*axis - d->prev_joy[axis_index]);
    }
    memcpy(out + obj->offset, &value, sizeof(value));
  }

  for (int i = 0; i < SAB_JOY_AXES; ++i) {
    int32_t* axis = joy_axis(&js, (uint8_t)(SAB_FO_X + i));
    d->prev_joy[i] = axis != NULL ? *axis : 0;
  }
  d->prev_joy_valid = true;
}
