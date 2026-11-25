/* DirectInput 7 module internals.
 *
 * Everything the runtime reports lives in host memory; guest objects only
 * hold a vtable VA and a small object index so no host pointer ever appears
 * in guest memory (see native/DESIGN.md).
 */
#ifndef SAB_DINPUT_INTERNAL_H
#define SAB_DINPUT_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "sab/guest.h"
#include "sab/gfx.h"

#include "dinput_layout.h"

/* ── HRESULTs (winerror.h values, see dinput.h) ────────────────────────── */
#define SAB_DI_OK 0x00000000u
#define SAB_DI_NOEFFECT 0x00000001u /* S_FALSE */
#define SAB_DI_BUFFEROVERFLOW 0x00000001u
#define SAB_DI_NOTATTACHED 0x00000001u
#define SAB_E_POINTER 0x80004003u
#define SAB_E_FAIL 0x80004005u
#define SAB_E_NOINTERFACE 0x80004002u
#define SAB_E_NOTIMPL 0x80004001u
#define SAB_E_OUTOFMEMORY 0x8007000Eu
#define SAB_DIERR_OLDDIRECTINPUTVERSION 0x8007047Eu
#define SAB_DIERR_BETADIRECTINPUTVERSION 0x80070481u
#define SAB_DIERR_DEVICENOTREG 0x80040154u
#define SAB_DIERR_NOTFOUND 0x80070002u
#define SAB_DIERR_OBJECTNOTFOUND 0x80070002u
#define SAB_DIERR_INVALIDPARAM 0x80070057u
#define SAB_DIERR_NOTINITIALIZED 0x80070015u
#define SAB_DIERR_ALREADYINITIALIZED 0x800700B7u
#define SAB_DIERR_NOAGGREGATION 0x80040110u
#define SAB_DIERR_INPUTLOST 0x8007001Eu
#define SAB_DIERR_ACQUIRED 0x800700AAu
#define SAB_DIERR_NOTACQUIRED 0x8007000Cu
#define SAB_DIERR_NOINTERFACE 0x80004002u
#define SAB_DIERR_UNSUPPORTED 0x80004001u
#define SAB_DIERR_NOTBUFFERED 0x80040207u

/* ── DirectInput constants ─────────────────────────────────────────────── */
#define SAB_DIDEVTYPE_MOUSE 2u
#define SAB_DIDEVTYPE_KEYBOARD 3u
#define SAB_DIDEVTYPE_JOYSTICK 4u
#define SAB_DI8DEVTYPE_SUBTYPE_JOYSTICK_GAMEPAD 4u
#define SAB_DI8DEVTYPE_SUBTYPE_MOUSE_TRADITIONAL 2u
#define SAB_DI8DEVTYPE_SUBTYPE_KEYBOARD_PCENH 4u

#define SAB_DIEDFL_ATTACHEDONLY 0x00000001u
#define SAB_DIEDFL_FORCEFEEDBACK 0x00000100u

#define SAB_DIDC_ATTACHED 0x00000001u

#define SAB_DISCL_EXCLUSIVE 0x00000001u
#define SAB_DISCL_NONEXCLUSIVE 0x00000002u
#define SAB_DISCL_FOREGROUND 0x00000004u
#define SAB_DISCL_BACKGROUND 0x00000008u

#define SAB_DIDF_ABSAXIS 0x00000001u
#define SAB_DIDF_RELAXIS 0x00000002u

#define SAB_DIDFT_RELAXIS 0x00000001u
#define SAB_DIDFT_ABSAXIS 0x00000002u
#define SAB_DIDFT_AXIS 0x00000003u
#define SAB_DIDFT_PSHBUTTON 0x00000004u
#define SAB_DIDFT_TGLBUTTON 0x00000008u
#define SAB_DIDFT_BUTTON 0x0000000Cu
#define SAB_DIDFT_POV 0x00000010u
#define SAB_DIDFT_COLLECTION 0x00000040u
#define SAB_DIDFT_NODATA 0x00000080u
#define SAB_DIDFT_ANYINSTANCE 0x00FFFF00u
#define SAB_DIDFT_INSTANCEMASK 0x00FFFF00u
#define SAB_DIDFT_OPTIONAL 0x80000000u
#define SAB_DIDFT_MAKEINSTANCE(n) ((uint32_t)(n) << 8)
#define SAB_DIDFT_GETINSTANCE(n) (uint16_t)(((n) >> 8) & 0xFFFFu)
#define SAB_DIDFT_GETTYPE(n) ((uint32_t)(n) & 0xFFu)

#define SAB_DIPH_DEVICE 0u
#define SAB_DIPH_BYOFFSET 1u
#define SAB_DIPH_BYID 2u

#define SAB_DIPROP_BUFFERSIZE 1u
#define SAB_DIPROP_AXISMODE 2u
#define SAB_DIPROP_GRANULARITY 3u
#define SAB_DIPROP_RANGE 4u
#define SAB_DIPROP_DEADZONE 5u
#define SAB_DIPROP_SATURATION 6u

#define SAB_DIPROPAXISMODE_ABS 0u
#define SAB_DIPROPAXISMODE_REL 1u

#define SAB_DIDOI_ASPECTPOSITION 0x00000100u

#define SAB_DIGDD_PEEK 0x00000001u

#define SAB_DIENUM_STOP 0u
#define SAB_DIENUM_CONTINUE 1u

#define SAB_DI_VERSION_3 0x0300u
#define SAB_DI_VERSION_7 0x0700u

#define SAB_WHEEL_DELTA 120

/* The game links c_dfDIJoystick (6 axes, 4 POVs, 32 buttons). */
#define SAB_JOY_AXES 6
#define SAB_JOY_POVS 4
#define SAB_JOY_BUTTONS 32

#define SAB_PAD_BUTTONS 10

/* Buffer bounds. DIPROP_BUFFERSIZE is an element count. */
#define SAB_MAX_BUFFER_EVENTS 4096u

#define SAB_MAX_FORMAT_OBJECTS 256u
#define SAB_MAX_DATA_SIZE 1024u

#define SAB_MAX_OBJECTS 16
#define SAB_MAX_DEVICES 8

#define SAB_MAX_SCANCODES 256u

/* ── GUIDs ─────────────────────────────────────────────────────────────── */
extern const sab_guid sab_iid_iunknown;
extern const sab_guid sab_iid_idirectinput_a;
extern const sab_guid sab_iid_idirectinput2_a;
extern const sab_guid sab_iid_idirectinput7_a;
extern const sab_guid sab_iid_idirectinputdevice_a;
extern const sab_guid sab_iid_idirectinputdevice2_a;
extern const sab_guid sab_iid_idirectinputdevice7_a;

extern const sab_guid sab_guid_sys_keyboard;
extern const sab_guid sab_guid_sys_mouse;
extern const sab_guid sab_guid_joystick;
extern const sab_guid sab_guid_x_axis;
extern const sab_guid sab_guid_y_axis;
extern const sab_guid sab_guid_z_axis;
extern const sab_guid sab_guid_rx_axis;
extern const sab_guid sab_guid_ry_axis;
extern const sab_guid sab_guid_rz_axis;
extern const sab_guid sab_guid_slider;
extern const sab_guid sab_guid_button;
extern const sab_guid sab_guid_pov;
extern const sab_guid sab_guid_key;

/* Synthetic instance GUID for the SDL-backed gamepad. Byte-compatible with
 * the Windows patch's virtual pad so saved configurations keep working. */
extern const sab_guid sab_guid_virtual_gamepad;

bool sab_guid_equal(const sab_guid* a, const sab_guid* b);

/* ── Parsed data format ────────────────────────────────────────────────── */
enum sab_format_kind {
  SAB_FO_NONE = 0,
  SAB_FO_KEY,
  SAB_FO_X,
  SAB_FO_Y,
  SAB_FO_Z,
  SAB_FO_RX,
  SAB_FO_RY,
  SAB_FO_RZ,
  SAB_FO_SLIDER0,
  SAB_FO_SLIDER1,
  SAB_FO_POV,
  SAB_FO_BUTTON,
};

struct sab_format_object {
  uint8_t kind;      /* enum sab_format_kind */
  uint8_t instance;  /* scan code, button number, POV number, slider number */
  uint8_t relative;  /* DIDFT_RELAXIS */
  uint32_t offset;   /* byte offset into the device state struct */
  uint32_t type;     /* DIDFT_* value as supplied by the guest */
};

struct sab_data_format {
  uint32_t size; /* dwDataSize */
  uint32_t count;
  struct sab_format_object objects[SAB_MAX_FORMAT_OBJECTS];
};

/* ── Devices ───────────────────────────────────────────────────────────── */
enum sab_device_type { SAB_DEV_KEYBOARD = 0, SAB_DEV_MOUSE, SAB_DEV_JOYSTICK };

struct sab_axis_config {
  int32_t range_min;
  int32_t range_max;
  uint32_t deadzone;  /* 0..10000, hundredths of a percent */
  uint32_t saturation; /* 0..10000 */
};

struct sab_buffer_event {
  uint32_t ofs;
  uint32_t data;
  uint32_t timestamp;
  uint32_t sequence;
};

struct sab_device {
  bool used;
  bool acquired;
  bool has_format;
  enum sab_device_type type;

  uint32_t coop_flags;
  uint32_t hwnd;
  uint32_t event_handle;
  bool relative_mode_set;

  struct sab_data_format fmt;

  struct sab_axis_config axes[SAB_JOY_AXES];
  uint32_t axis_mode; /* SAB_DIPROPAXISMODE_ABS/REL */

  /* Relative displacement accumulated since the last GetDeviceState. */
  int32_t rel_x, rel_y, rel_z;

  /* Previous joystick axes for DIPROP_AXISMODE relative reporting. */
  int32_t prev_joy[SAB_JOY_AXES];
  bool prev_joy_valid;

  struct sab_buffer_event* buffer;
  uint32_t buffer_capacity;
  uint32_t buffer_head;
  uint32_t buffer_count;
  bool overflow;

  int refs;
  uint32_t object_va;
};

/* ── Host objects ──────────────────────────────────────────────────────── */
enum sab_object_kind { SAB_OBJ_NONE = 0, SAB_OBJ_DINPUT, SAB_OBJ_DEVICE };

struct sab_object {
  bool used;
  enum sab_object_kind kind;
  uint32_t va;
  int refs;
  int device_index;
};

/* Implemented in dinput.c; shared by both object kinds. */
uint32_t sab_object_alloc(enum sab_object_kind kind, int device_index, uint32_t vtable_va);
struct sab_object* sab_object_from_this(uint32_t this_va, enum sab_object_kind kind);
void sab_object_addref(struct sab_object* o);
void sab_object_release(struct sab_object* o);
uint32_t sab_dinput_device_vtable(void);

/* ── Gamepad state (XInput conventions: Y up-positive, trigger 0..255) ─── */
struct sab_pad_state {
  bool connected;
  uint16_t buttons;
  uint8_t left_trigger;
  uint8_t right_trigger;
  int16_t lx, ly, rx, ry;
};

/* XInput button masks used by the Windows patch's mapping. */
#define SAB_XBTN_DPAD_UP 0x0001u
#define SAB_XBTN_DPAD_DOWN 0x0002u
#define SAB_XBTN_DPAD_LEFT 0x0004u
#define SAB_XBTN_DPAD_RIGHT 0x0008u
#define SAB_XBTN_START 0x0010u
#define SAB_XBTN_BACK 0x0020u
#define SAB_XBTN_LTHUMB 0x0040u
#define SAB_XBTN_RTHUMB 0x0080u
#define SAB_XBTN_LSHOULDER 0x0100u
#define SAB_XBTN_RSHOULDER 0x0200u
#define SAB_XBTN_A 0x1000u
#define SAB_XBTN_B 0x2000u
#define SAB_XBTN_X 0x4000u
#define SAB_XBTN_Y 0x8000u

#define SAB_THUMB_DEADZONE 7849
#define SAB_TRIGGER_DEADZONE 30
#define SAB_MOUSE_PIXELS_PER_SECOND 900.0f

/* ── Shared input state ────────────────────────────────────────────────── */
struct sab_input_state {
  bool initialised;

  /* Keyboard level state indexed by DIK scan code. */
  uint8_t keyboard[SAB_MAX_SCANCODES];

  /* Mouse buttons indexed by DirectInput button number (0 left, 1 right,
   * 2 middle, 3 X1, 4 X2). */
  uint8_t mouse_buttons[8];

  /* Buffered-data sequence counter, shared by all devices. */
  uint32_t sequence;

  /* Gamepad backend. */
  bool gamepad_init_done;
  bool gamepad_available;
  bool gamepad_overridden; /* tests inject a pad state directly */
  struct sab_pad_state pad;
  SDL_Gamepad* gamepad;

  /* Gamepad-to-cursor conversion. */
  float cursor_carry_x;
  float cursor_carry_y;
  uint64_t cursor_last_ms;
  bool synthetic_space;
  bool synthetic_escape;
  bool synthetic_mouse_left;
};

extern struct sab_input_state g_input;
extern struct sab_device g_devices[SAB_MAX_DEVICES];
extern struct sab_object g_objects[SAB_MAX_OBJECTS];

/* ── input.c ───────────────────────────────────────────────────────────── */
void sab_input_global_init(void);
void sab_input_lock(void);
void sab_input_unlock(void);

void sab_keyboard_set(uint32_t dik, bool down, uint32_t timestamp);
void sab_keyboard_clear(void);
void sab_mouse_add_motion(int32_t dx, int32_t dy, uint32_t timestamp);
void sab_mouse_add_wheel(int32_t dz, uint32_t timestamp);
void sab_mouse_set_button(uint32_t index, bool down, uint32_t timestamp);
void sab_mouse_clear_buttons(void);

uint32_t sab_time_ms(void);

/* Tests: replace the SDL gamepad with a synthetic pad state. */
void sab_dinput_test_set_pad(const struct sab_pad_state* pad, bool connected);
void sab_dinput_test_clear_pad(void);

/* ── device.c ──────────────────────────────────────────────────────────── */
uint32_t sab_device_object_create(enum sab_device_type type);
void sab_device_destroy(struct sab_device* d);
void sab_device_instance_info(enum sab_device_type type, sab_dideviceinstancea* out,
                              uint32_t size);
void sab_device_buffer_event(struct sab_device* d, uint32_t ofs, uint32_t data, uint32_t timestamp);
void sab_device_buffer_reset(struct sab_device* d);
void sab_device_parse_format(const sab_didat_format* df, struct sab_data_format* fmt);

/* Distributes level changes to every acquired device of the matching type,
 * translating them into format offsets and buffered DIDEVICEOBJECTDATA. */
void sab_keyboard_emit(uint32_t dik, uint8_t value, uint32_t timestamp);
void sab_mouse_emit_motion(int32_t dx, int32_t dy, int32_t dz, bool has_xy, bool has_z,
                           uint32_t timestamp);
void sab_mouse_emit_button(uint32_t index, bool down, uint32_t timestamp);

/* ── keyboard.c ────────────────────────────────────────────────────────── */
uint8_t sab_dik_from_scancode(uint32_t scancode);
void sab_keyboard_fill_state(const struct sab_data_format* fmt, uint8_t* out);

/* ── mouse.c ───────────────────────────────────────────────────────────── */
void sab_mouse_fill_state(struct sab_device* d, int32_t dx, int32_t dy, int32_t dz,
                          uint8_t* out);

/* ── joystick.c ────────────────────────────────────────────────────────── */
void sab_joystick_refresh(void);
bool sab_joystick_connected(void);
const char* sab_joystick_name(void);
void sab_joystick_release(void);
void sab_joystick_poll_extras(void);
void sab_joystick_fill_state(struct sab_device* d, uint8_t* out);

int16_t sab_joy_configured_deadzone(uint32_t deadzone_pct);
int16_t sab_joy_apply_deadzone(int16_t value, int16_t deadzone);
int32_t sab_joy_scale_axis(int32_t raw, int32_t range_min, int32_t range_max);
int32_t sab_joy_scale_trigger(uint8_t raw, int32_t range_min, int32_t range_max);
int sab_joy_cursor_pixels(float* carry, int value, float seconds);

/* Builds the DIJOYSTATE-equivalent fields from a pad state and axis config. */
void sab_joy_build_state(const struct sab_pad_state* pad,
                         const struct sab_axis_config axes[SAB_JOY_AXES],
                         struct sab_dijoystate* out);

#endif
