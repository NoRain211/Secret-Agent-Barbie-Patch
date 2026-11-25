/* Unit tests for the DirectInput 7 module. No game files, no display: SDL
 * runs with the dummy video/audio drivers and the fake core provides guest
 * memory, the export registry and COM dispatch.
 */
#include <stdio.h>
#include <string.h>

#include "sab/testsupport.h"

#include "dinput_internal.h"

/* COM method indices (vtable order). */
enum {
  DI_QI = 0,
  DI_ADDREF,
  DI_RELEASE,
  DI_CREATEDEVICE,
  DI_ENUMDEVICES,
  DI_GETDEVICESTATUS,
  DI_RUNCONTROLPANEL,
  DI_INITIALIZE,
  DI_FINDDEVICE,
  DI_CREATEDEVICEEX,
};

enum {
  DEV_QI = 0,
  DEV_ADDREF,
  DEV_RELEASE,
  DEV_GETCAPABILITIES,
  DEV_ENUMOBJECTS,
  DEV_GETPROPERTY,
  DEV_SETPROPERTY,
  DEV_ACQUIRE,
  DEV_UNACQUIRE,
  DEV_GETDEVICESTATE,
  DEV_GETDEVICEDATA,
  DEV_SETDATAFORMAT,
  DEV_SETEVENTNOTIFICATION,
  DEV_SETCOOPERATIVELEVEL,
  DEV_GETOBJECTINFO,
  DEV_GETDEVICEINFO,
  DEV_RUNCONTROLPANEL,
  DEV_INITIALIZE,
  DEV_CREATEEFFECT,
  DEV_ENUMEFFECTS,
  DEV_GETEFFECTINFO,
  DEV_GETFORCEFEEDBACKSTATE,
  DEV_SENDFORCEFEEDBACKCOMMAND,
  DEV_ENUMCREATEDEFFECTOBJECTS,
  DEV_ESCAPE,
  DEV_POLL,
  DEV_SENDDEVICEDATA,
  DEV_ENUMEFFECTSINFILE,
  DEV_WRITEEFFECTTOFILE,
  DEV_COUNT,
};

struct dod {
  uint32_t ofs;
  uint32_t data;
  uint32_t timestamp;
  uint32_t sequence;
};

static uint32_t g_di;

/* ── Guest helpers ─────────────────────────────────────────────────────── */

static uint32_t put_guid(const sab_guid* guid) {
  uint32_t va = sab_guest_alloc((uint32_t)sizeof(*guid), 4);
  SAB_CHECK(va != 0);
  memcpy(SAB_G2H(va), guid, sizeof(*guid));
  return va;
}

static uint32_t make_data_format(uint32_t flags, uint32_t data_size, uint32_t count,
                                 uint32_t objects_va) {
  uint32_t va = sab_guest_alloc((uint32_t)sizeof(sab_didat_format), 4);
  sab_didat_format df;
  memset(&df, 0, sizeof(df));
  df.dwSize = sizeof(df);
  df.dwObjSize = sizeof(sab_diobject_dataformat);
  df.dwFlags = flags;
  df.dwDataSize = data_size;
  df.dwNumObjs = count;
  df.rgodf = objects_va;
  memcpy(SAB_G2H(va), &df, sizeof(df));
  return va;
}

static void set_object(uint32_t table, uint32_t index, uint32_t guid_va, uint32_t ofs,
                       uint32_t type) {
  uint32_t va = table + index * (uint32_t)sizeof(sab_diobject_dataformat);
  sab_wr32(va + 0, guid_va);
  sab_wr32(va + 4, ofs);
  sab_wr32(va + 8, type);
  sab_wr32(va + 12, 0);
}

/* c_dfDIKeyboard equivalent: 256 keys, one byte each. */
static uint32_t build_keyboard_format(void) {
  uint32_t key = put_guid(&sab_guid_key);
  uint32_t objects = sab_guest_alloc(256 * (uint32_t)sizeof(sab_diobject_dataformat), 4);
  for (uint32_t i = 0; i < 256; ++i) {
    set_object(objects, i, key, i,
               SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(i) | SAB_DIDFT_OPTIONAL);
  }
  return make_data_format(SAB_DIDF_RELAXIS, 256, 256, objects);
}

/* c_dfDIMouse equivalent: DIMOUSESTATE, 16 bytes, 7 objects. */
static uint32_t build_mouse_format(void) {
  uint32_t x = put_guid(&sab_guid_x_axis);
  uint32_t y = put_guid(&sab_guid_y_axis);
  uint32_t z = put_guid(&sab_guid_z_axis);
  uint32_t objects = sab_guest_alloc(7 * (uint32_t)sizeof(sab_diobject_dataformat), 4);
  const uint32_t any_rel = SAB_DIDFT_RELAXIS | SAB_DIDFT_ANYINSTANCE | SAB_DIDFT_OPTIONAL;
  set_object(objects, 0, x, 0, any_rel);
  set_object(objects, 1, y, 4, any_rel);
  set_object(objects, 2, z, 8, any_rel);
  for (uint32_t i = 0; i < 4; ++i) {
    set_object(objects, 3 + i, 0, 12 + i,
               SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(i) | SAB_DIDFT_OPTIONAL);
  }
  return make_data_format(SAB_DIDF_RELAXIS, 16, 7, objects);
}

/* c_dfDIJoystick equivalent: DIJOYSTATE, 80 bytes, 44 objects. */
static uint32_t build_joystick_format(void) {
  static const sab_guid* axis_guids[SAB_JOY_AXES] = {
      &sab_guid_x_axis, &sab_guid_y_axis, &sab_guid_z_axis,
      &sab_guid_rx_axis, &sab_guid_ry_axis, &sab_guid_rz_axis,
  };
  uint32_t objects = sab_guest_alloc(44 * (uint32_t)sizeof(sab_diobject_dataformat), 4);
  const uint32_t any_abs = SAB_DIDFT_ABSAXIS | SAB_DIDFT_ANYINSTANCE | SAB_DIDFT_OPTIONAL;
  for (uint32_t i = 0; i < SAB_JOY_AXES; ++i) {
    set_object(objects, i, put_guid(axis_guids[i]), i * 4, any_abs);
  }
  uint32_t slider = put_guid(&sab_guid_slider);
  set_object(objects, 6, slider, 24, any_abs);
  set_object(objects, 7, slider, 28, any_abs);
  uint32_t pov = put_guid(&sab_guid_pov);
  for (uint32_t i = 0; i < 4; ++i) {
    set_object(objects, 8 + i, pov, 32 + i * 4,
               SAB_DIDFT_POV | SAB_DIDFT_ANYINSTANCE | SAB_DIDFT_OPTIONAL);
  }
  for (uint32_t i = 0; i < 32; ++i) {
    set_object(objects, 12 + i, 0, 48 + i,
               SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(i) | SAB_DIDFT_OPTIONAL);
  }
  return make_data_format(SAB_DIDF_ABSAXIS, 80, 44, objects);
}

/* ── DirectInput / device call helpers ─────────────────────────────────── */

static uint32_t create_direct_input(uint32_t version, uint32_t* hr_out) {
  uint32_t ppdi = sab_guest_alloc(4, 4);
  uint32_t fn = sab_lookup_export("DINPUT.DLL", "DirectInputCreateA", 0);
  SAB_CHECK(fn != 0);
  uint32_t hr = sab_test_call(fn, 4, 0x00400000u, version, ppdi, 0);
  if (hr_out != NULL) *hr_out = hr;
  return sab_rd32(ppdi);
}

static uint32_t create_device(const sab_guid* guid, uint32_t* hr_out) {
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t hr = sab_test_com_call(g_di, DI_CREATEDEVICE, 3, put_guid(guid), out, 0);
  if (hr_out != NULL) *hr_out = hr;
  return sab_rd32(out);
}

static uint32_t create_device_ex(const sab_guid* guid, const sab_guid* iid, uint32_t* hr_out) {
  uint32_t out = sab_guest_alloc(4, 4);
  uint32_t hr = sab_test_com_call(g_di, DI_CREATEDEVICEEX, 4, put_guid(guid), put_guid(iid), out, 0);
  if (hr_out != NULL) *hr_out = hr;
  return sab_rd32(out);
}

static uint32_t set_format(uint32_t device, uint32_t format_va) {
  return sab_test_com_call(device, DEV_SETDATAFORMAT, 1, format_va);
}

static uint32_t set_coop(uint32_t device, uint32_t hwnd, uint32_t flags) {
  return sab_test_com_call(device, DEV_SETCOOPERATIVELEVEL, 2, hwnd, flags);
}

static uint32_t acquire(uint32_t device) { return sab_test_com_call(device, DEV_ACQUIRE, 0); }

static void get_state(uint32_t device, void* out, uint32_t cb) {
  uint32_t va = sab_guest_alloc(cb, 4);
  SAB_CHECK(sab_test_com_call(device, DEV_GETDEVICESTATE, 2, cb, va) == SAB_DI_OK);
  memcpy(out, SAB_G2H(va), cb);
}

static uint32_t get_state_hr(uint32_t device, void* out, uint32_t cb) {
  uint32_t va = sab_guest_alloc(cb != 0 ? cb : 1, 4);
  uint32_t hr = sab_test_com_call(device, DEV_GETDEVICESTATE, 2, cb, va);
  if (out != NULL && cb != 0) memcpy(out, SAB_G2H(va), cb);
  return hr;
}

static uint32_t get_data(uint32_t device, struct dod* out, uint32_t max, uint32_t flags,
                         uint32_t* hr_out) {
  uint32_t array = sab_guest_alloc(max * (uint32_t)sizeof(struct dod), 4);
  uint32_t count_va = sab_guest_alloc(4, 4);
  sab_wr32(count_va, max);
  uint32_t hr = sab_test_com_call(device, DEV_GETDEVICEDATA, 4, (uint32_t)sizeof(struct dod),
                                  array, count_va, flags);
  uint32_t count = sab_rd32(count_va);
  if (hr_out != NULL) *hr_out = hr;
  if (out != NULL && count != 0) memcpy(out, SAB_G2H(array), count * sizeof(struct dod));
  return count;
}

static uint32_t get_pending_count(uint32_t device, uint32_t* hr_out) {
  uint32_t count_va = sab_guest_alloc(4, 4);
  sab_wr32(count_va, 0xFFFFFFFFu);
  uint32_t hr = sab_test_com_call(device, DEV_GETDEVICEDATA, 4, (uint32_t)sizeof(struct dod), 0,
                                  count_va, 0);
  if (hr_out != NULL) *hr_out = hr;
  return sab_rd32(count_va);
}

static uint32_t set_dword_prop(uint32_t device, uint32_t prop, uint32_t obj, uint32_t how,
                               uint32_t value) {
  uint32_t va = sab_guest_alloc((uint32_t)sizeof(sab_dipropdword), 4);
  sab_dipropdword dw;
  memset(&dw, 0, sizeof(dw));
  dw.diph.dwSize = sizeof(dw);
  dw.diph.dwHeaderSize = sizeof(sab_dipropheader);
  dw.diph.dwObj = obj;
  dw.diph.dwHow = how;
  dw.dwData = value;
  memcpy(SAB_G2H(va), &dw, sizeof(dw));
  return sab_test_com_call(device, DEV_SETPROPERTY, 2, prop, va);
}

static uint32_t get_dword_prop(uint32_t device, uint32_t prop, uint32_t obj, uint32_t how,
                               uint32_t* value) {
  uint32_t va = sab_guest_alloc((uint32_t)sizeof(sab_dipropdword), 4);
  sab_dipropdword dw;
  memset(&dw, 0, sizeof(dw));
  dw.diph.dwSize = sizeof(dw);
  dw.diph.dwHeaderSize = sizeof(sab_dipropheader);
  dw.diph.dwObj = obj;
  dw.diph.dwHow = how;
  memcpy(SAB_G2H(va), &dw, sizeof(dw));
  uint32_t hr = sab_test_com_call(device, DEV_GETPROPERTY, 2, prop, va);
  memcpy(&dw, SAB_G2H(va), sizeof(dw));
  if (value != NULL) *value = dw.dwData;
  return hr;
}

static uint32_t set_range_prop(uint32_t device, uint32_t obj, uint32_t how, int32_t min,
                               int32_t max) {
  uint32_t va = sab_guest_alloc((uint32_t)sizeof(sab_diproprange), 4);
  sab_diproprange pr;
  memset(&pr, 0, sizeof(pr));
  pr.diph.dwSize = sizeof(pr);
  pr.diph.dwHeaderSize = sizeof(sab_dipropheader);
  pr.diph.dwObj = obj;
  pr.diph.dwHow = how;
  pr.lMin = min;
  pr.lMax = max;
  memcpy(SAB_G2H(va), &pr, sizeof(pr));
  return sab_test_com_call(device, DEV_SETPROPERTY, 2, SAB_DIPROP_RANGE, va);
}

static uint32_t get_range_prop(uint32_t device, uint32_t obj, uint32_t how, int32_t* min,
                               int32_t* max) {
  uint32_t va = sab_guest_alloc((uint32_t)sizeof(sab_diproprange), 4);
  sab_diproprange pr;
  memset(&pr, 0, sizeof(pr));
  pr.diph.dwSize = sizeof(pr);
  pr.diph.dwHeaderSize = sizeof(sab_dipropheader);
  pr.diph.dwObj = obj;
  pr.diph.dwHow = how;
  memcpy(SAB_G2H(va), &pr, sizeof(pr));
  uint32_t hr = sab_test_com_call(device, DEV_GETPROPERTY, 2, SAB_DIPROP_RANGE, va);
  memcpy(&pr, SAB_G2H(va), sizeof(pr));
  if (min != NULL) *min = pr.lMin;
  if (max != NULL) *max = pr.lMax;
  return hr;
}

/* ── SDL event helpers ─────────────────────────────────────────────────── */

static void ev_key(SDL_Scancode scancode, bool down, bool repeat) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.scancode = scancode;
  e.key.down = down;
  e.key.repeat = repeat;
  sab_input_handle_event(&e);
}

static void ev_motion(float dx, float dy) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.xrel = dx;
  e.motion.yrel = dy;
  sab_input_handle_event(&e);
}

static void ev_wheel(float y) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = SDL_EVENT_MOUSE_WHEEL;
  e.wheel.y = y;
  e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
  sab_input_handle_event(&e);
}

static void ev_button(uint8_t button, bool down) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  e.button.button = button;
  e.button.down = down;
  sab_input_handle_event(&e);
}

static void release_all_devices(void) {
  for (int i = 0; i < SAB_MAX_OBJECTS; ++i) {
    if (g_objects[i].used && g_objects[i].kind == SAB_OBJ_DEVICE) {
      sab_object_release(&g_objects[i]);
    }
  }
  sab_keyboard_clear();
  sab_mouse_clear_buttons();
}

/* ── Test: layouts and vtable order ────────────────────────────────────── */

static void test_layouts_and_vtable(void) {
  SAB_CHECK(sizeof(sab_guid) == 16);
  SAB_CHECK(sizeof(sab_didat_format) == 24);
  SAB_CHECK(sizeof(sab_diobject_dataformat) == 16);
  SAB_CHECK(sizeof(sab_dideviceinstancea) == 580);
  SAB_CHECK(sizeof(sab_dideviceobjectinstancea) == 316);
  SAB_CHECK(sizeof(sab_dideviceobjectdata) == 16);
  SAB_CHECK(sizeof(sab_didevcaps) == 44);
  SAB_CHECK(sizeof(sab_dipropheader) == 16);
  SAB_CHECK(sizeof(sab_diproprange) == 24);
  SAB_CHECK(sizeof(sab_dipropdword) == 20);
  SAB_CHECK(sizeof(sab_dimousestate) == 16);
  SAB_CHECK(sizeof(sab_dimousestate2) == 20);
  SAB_CHECK(sizeof(sab_dijoystate) == 80);

  /* Every vtable entry must be a registered host function. */
  uint32_t dinput_vtable = sab_rd32(g_di);
  for (uint32_t i = 0; i < 10; ++i) SAB_CHECK(sab_rd32(dinput_vtable + 4 * i) != 0);

  uint32_t keyboard = create_device(&sab_guid_sys_keyboard, NULL);
  uint32_t device_vtable = sab_rd32(keyboard);
  for (uint32_t i = 0; i < DEV_COUNT; ++i) SAB_CHECK(sab_rd32(device_vtable + 4 * i) != 0);

  /* IDirectInput: indices 0..9 in the documented order. */
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(g_di, DI_QI, 2, put_guid(&sab_iid_idirectinput7_a), out) ==
            SAB_DI_OK);
  SAB_CHECK(sab_rd32(out) == g_di);
  SAB_CHECK(sab_test_com_call(g_di, DI_INITIALIZE, 2, 0, 0x0700) ==
            SAB_DIERR_ALREADYINITIALIZED);
  SAB_CHECK(sab_test_com_call(g_di, DI_RUNCONTROLPANEL, 2, 0, 0) == SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(g_di, DI_GETDEVICESTATUS, 1, put_guid(&sab_guid_sys_keyboard)) ==
            SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(g_di, DI_GETDEVICESTATUS, 1, put_guid(&sab_guid_sys_mouse)) ==
            SAB_DI_OK);
  sab_guid unknown = {0};
  unknown.data1 = 0x12345678;
  SAB_CHECK(sab_test_com_call(g_di, DI_GETDEVICESTATUS, 1, put_guid(&unknown)) ==
            SAB_DIERR_NOTFOUND);

  /* FindDevice sits at index 8 and fills the instance GUID. */
  uint32_t guid_out = sab_guest_alloc(16, 4);
  uint32_t name = sab_guest_strdup("Keyboard");
  SAB_CHECK(sab_test_com_call(g_di, DI_FINDDEVICE, 3, put_guid(&sab_guid_sys_keyboard), name,
                              guid_out) == SAB_DI_OK);
  sab_guid found;
  memcpy(&found, SAB_G2H(guid_out), 16);
  SAB_CHECK(sab_guid_equal(&found, &sab_guid_sys_keyboard));

  /* CreateDeviceEx sits at index 9. */
  uint32_t hr;
  uint32_t via_ex = create_device_ex(&sab_guid_sys_mouse, &sab_iid_idirectinputdevice7_a, &hr);
  SAB_CHECK(hr == SAB_DI_OK && via_ex != 0);
  SAB_CHECK(sab_test_com_call(via_ex, DEV_RELEASE, 0) == 0);

  /* Device QI returns the same object for every interface revision. */
  SAB_CHECK(sab_test_com_call(keyboard, DEV_QI, 2, put_guid(&sab_iid_idirectinputdevice2_a),
                              out) == SAB_DI_OK);
  SAB_CHECK(sab_rd32(out) == keyboard);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_QI, 2, put_guid(&sab_guid_sys_mouse), out) ==
            SAB_DIERR_NOINTERFACE);

  /* Release drops the extra reference; the device is gone afterwards. */
  SAB_CHECK(sab_test_com_call(keyboard, DEV_RELEASE, 0) == 1);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_RELEASE, 0) == 0);
  bool alive = false;
  for (int i = 0; i < SAB_MAX_DEVICES; ++i) alive = alive || g_devices[i].used;
  SAB_CHECK(!alive);
}

/* ── Test: export semantics ────────────────────────────────────────────── */

static void test_export(void) {
  uint32_t hr = 0;
  uint32_t ppdi = sab_guest_alloc(4, 4);
  uint32_t fn = sab_lookup_export("DINPUT.DLL", "DirectInputCreateA", 0);

  sab_wr32(ppdi, 0xDEADBEEF);
  SAB_CHECK(sab_test_call(fn, 4, 0, 0x0700, 0, 0) == SAB_E_POINTER);
  SAB_CHECK(sab_test_call(fn, 4, 0, 0x0800, ppdi, 0) == SAB_DIERR_BETADIRECTINPUTVERSION);
  SAB_CHECK(sab_rd32(ppdi) == 0);
  SAB_CHECK(sab_test_call(fn, 4, 0, 0x0100, ppdi, 0) == SAB_DIERR_OLDDIRECTINPUTVERSION);
  SAB_CHECK(sab_test_call(fn, 4, 0, 0x0700, ppdi, 0x1234) == SAB_DIERR_NOAGGREGATION);

  /* Older interface versions are accepted; QI upgrades them. */
  uint32_t legacy = create_direct_input(0x0300, &hr);
  SAB_CHECK(hr == SAB_DI_OK && legacy != 0);
  uint32_t out = sab_guest_alloc(4, 4);
  SAB_CHECK(sab_test_com_call(legacy, DI_QI, 2, put_guid(&sab_iid_idirectinput7_a), out) ==
            SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(legacy, DI_RELEASE, 0) == 1); /* QI added a reference */
  SAB_CHECK(sab_test_com_call(legacy, DI_RELEASE, 0) == 0);

  /* Unknown device GUIDs are rejected. */
  sab_guid unknown = {0};
  unknown.data1 = 0xABCDEF01;
  SAB_CHECK(create_device(&unknown, &hr) == 0);
  SAB_CHECK(hr == SAB_DIERR_DEVICENOTREG);

  uint32_t wrong_iid = create_device_ex(&sab_guid_sys_keyboard, &sab_iid_idirectinput7_a, &hr);
  SAB_CHECK(hr == SAB_DIERR_NOINTERFACE && wrong_iid == 0);
}

/* ── Test: DIK table ───────────────────────────────────────────────────── */

static void test_dik_table(void) {
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_A) == 0x1E);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_Z) == 0x2C);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_1) == 0x02);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_0) == 0x0B);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_RETURN) == 0x1C);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_ESCAPE) == 0x01);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_SPACE) == 0x39);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_SEMICOLON) == 0x27);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_GRAVE) == 0x29);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_LSHIFT) == 0x2A);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_LCTRL) == 0x1D);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_RALT) == 0xB8);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_F1) == 0x3B);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_F11) == 0x57);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_KP_5) == 0x4C);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_KP_ENTER) == 0x9C);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_UP) == 0xC8);
  SAB_CHECK(sab_dik_from_scancode(SDL_SCANCODE_DELETE) == 0xD3);
  SAB_CHECK(sab_dik_from_scancode(0xFFFF) == 0);
}

/* ── Test: keyboard state and buffered data ────────────────────────────── */

static void test_keyboard(void) {
  uint32_t hr;
  uint32_t keyboard = create_device(&sab_guid_sys_keyboard, &hr);
  SAB_CHECK(hr == SAB_DI_OK);

  uint32_t caps_va = sab_guest_alloc(44, 4);
  sab_wr32(caps_va, 44);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_GETCAPABILITIES, 1, caps_va) == SAB_DI_OK);
  SAB_CHECK(sab_rd32(caps_va + 8) == (SAB_DIDEVTYPE_KEYBOARD | (4u << 8)));
  SAB_CHECK(sab_rd32(caps_va + 12) == 0);
  SAB_CHECK(sab_rd32(caps_va + 16) == 256);

  /* A short DIDEVCAPS must also be accepted. */
  sab_wr32(caps_va, 24);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_GETCAPABILITIES, 1, caps_va) == SAB_DI_OK);
  sab_wr32(caps_va, 16);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_GETCAPABILITIES, 1, caps_va) ==
            SAB_DIERR_INVALIDPARAM);

  /* Acquire before a data format is installed fails. */
  SAB_CHECK(acquire(keyboard) == SAB_DIERR_NOTINITIALIZED);
  SAB_CHECK(set_format(keyboard, build_keyboard_format()) == SAB_DI_OK);
  SAB_CHECK(set_coop(keyboard, 0, SAB_DISCL_NONEXCLUSIVE | SAB_DISCL_BACKGROUND) == SAB_DI_OK);

  uint8_t state[256];
  SAB_CHECK(get_state_hr(keyboard, state, 256) == SAB_DIERR_NOTACQUIRED);
  SAB_CHECK(acquire(keyboard) == SAB_DI_OK);
  SAB_CHECK(acquire(keyboard) == SAB_DI_NOEFFECT);

  get_state(keyboard, state, 256);
  for (int i = 0; i < 256; ++i) SAB_CHECK(state[i] == 0);

  ev_key(SDL_SCANCODE_A, true, false);
  get_state(keyboard, state, 256);
  SAB_CHECK(state[0x1E] == 0x80);
  SAB_CHECK(state[0x1F] == 0x00);

  /* Auto-repeat must not change the level state. */
  ev_key(SDL_SCANCODE_A, true, true);
  get_state(keyboard, state, 256);
  SAB_CHECK(state[0x1E] == 0x80);

  ev_key(SDL_SCANCODE_A, false, false);
  get_state(keyboard, state, 256);
  SAB_CHECK(state[0x1E] == 0x00);

  /* A short buffer is truncated without writing past its end. */
  uint32_t small = sab_guest_alloc(64, 4);
  memset(SAB_G2H(small), 0xA5, 64);
  ev_key(SDL_SCANCODE_B, true, false);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_GETDEVICESTATE, 2, 8, small) == SAB_DI_OK);
  for (int i = 8; i < 64; ++i) SAB_CHECK(((uint8_t*)SAB_G2H(small))[i] == 0xA5);
  uint8_t wide[300];
  memset(wide, 0xA5, sizeof(wide));
  uint32_t wide_va = sab_guest_alloc(sizeof(wide), 4);
  memcpy(SAB_G2H(wide_va), wide, sizeof(wide));
  SAB_CHECK(sab_test_com_call(keyboard, DEV_GETDEVICESTATE, 2, (uint32_t)sizeof(wide),
                              wide_va) == SAB_DI_OK);
  memcpy(wide, SAB_G2H(wide_va), sizeof(wide));
  SAB_CHECK(wide[0x30] == 0x80);
  SAB_CHECK(wide[256] == 0); /* tail zeroed, not copied as garbage */
  ev_key(SDL_SCANCODE_B, false, false);

  /* Buffered input: not configured yet. */
  struct dod data[8];
  SAB_CHECK(get_data(keyboard, data, 8, 0, &hr) == 0);
  SAB_CHECK(hr == SAB_DIERR_NOTBUFFERED);

  SAB_CHECK(set_dword_prop(keyboard, SAB_DIPROP_BUFFERSIZE, 0, SAB_DIPH_DEVICE, 4) == SAB_DI_OK);
  uint32_t buffer_size = 0;
  SAB_CHECK(get_dword_prop(keyboard, SAB_DIPROP_BUFFERSIZE, 0, SAB_DIPH_DEVICE, &buffer_size) ==
            SAB_DI_OK);
  SAB_CHECK(buffer_size == 4);

  ev_key(SDL_SCANCODE_A, true, false);
  ev_key(SDL_SCANCODE_B, true, false);
  ev_key(SDL_SCANCODE_A, false, false);

  uint32_t pending = get_pending_count(keyboard, &hr);
  SAB_CHECK(hr == SAB_DI_OK && pending == 3);

  uint32_t count = get_data(keyboard, data, 8, SAB_DIGDD_PEEK, &hr);
  SAB_CHECK(hr == SAB_DI_OK && count == 3);
  SAB_CHECK(data[0].ofs == 0x1E && data[0].data == 0x80);
  SAB_CHECK(data[1].ofs == 0x30 && data[1].data == 0x80);
  SAB_CHECK(data[2].ofs == 0x1E && data[2].data == 0x00);
  SAB_CHECK(data[0].sequence < data[1].sequence && data[1].sequence < data[2].sequence);

  /* PEEK leaves the queue intact. */
  SAB_CHECK(get_pending_count(keyboard, &hr) == 3);
  count = get_data(keyboard, data, 8, 0, &hr);
  SAB_CHECK(hr == SAB_DI_OK && count == 3);
  SAB_CHECK(get_pending_count(keyboard, &hr) == 0);

  /* Overflow drops new events and reports DI_BUFFEROVERFLOW once. */
  SAB_CHECK(set_dword_prop(keyboard, SAB_DIPROP_BUFFERSIZE, 0, SAB_DIPH_DEVICE, 2) == SAB_DI_OK);
  ev_key(SDL_SCANCODE_C, true, false);
  ev_key(SDL_SCANCODE_D, true, false);
  ev_key(SDL_SCANCODE_E, true, false);
  count = get_data(keyboard, data, 8, SAB_DIGDD_PEEK, &hr);
  SAB_CHECK(count == 2 && hr == SAB_DI_BUFFEROVERFLOW);
  count = get_data(keyboard, data, 8, 0, &hr);
  SAB_CHECK(count == 2 && hr == SAB_DI_BUFFEROVERFLOW);
  SAB_CHECK(get_data(keyboard, data, 8, 0, &hr) == 0 && hr == SAB_DI_OK);
  ev_key(SDL_SCANCODE_C, false, false);
  ev_key(SDL_SCANCODE_D, false, false);
  ev_key(SDL_SCANCODE_E, false, false);

  /* GetDeviceData rejects the wrong element size. */
  SAB_CHECK(sab_test_com_call(keyboard, DEV_GETDEVICEDATA, 4, 12, 0, 0, 0) ==
            SAB_DIERR_INVALIDPARAM);

  SAB_CHECK(sab_test_com_call(keyboard, DEV_UNACQUIRE, 0) == SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(keyboard, DEV_UNACQUIRE, 0) == SAB_DI_NOEFFECT);
  SAB_CHECK(get_state_hr(keyboard, state, 256) == SAB_DIERR_NOTACQUIRED);
  (void)get_data(keyboard, data, 8, 0, &hr);
  SAB_CHECK(hr == SAB_DIERR_NOTACQUIRED);

  SAB_CHECK(sab_test_com_call(keyboard, DEV_RELEASE, 0) == 0);
}

/* ── Test: device info and object enumeration ──────────────────────────── */

static uint32_t g_enum_count;
static uint32_t g_enum_ref;
static uint32_t g_enum_limit;
static uint32_t g_enum_offsets[8];
static sab_guid g_enum_guids[8];

static void enum_object_cb(void) {
  uint32_t info = ARG(0);
  uint32_t ref = ARG(1);
  sab_dideviceobjectinstancea oi;
  memcpy(&oi, SAB_G2H(info), sizeof(oi));
  g_enum_ref = ref;
  if (g_enum_count < 8) {
    g_enum_offsets[g_enum_count] = oi.dwOfs;
    g_enum_guids[g_enum_count] = oi.guidType;
  }
  g_enum_count++;
  g_eax = (g_enum_count >= g_enum_limit) ? 0u : 1u;
}

static void test_device_info_and_objects(void) {
  uint32_t mouse = create_device(&sab_guid_sys_mouse, NULL);
  SAB_CHECK(mouse != 0);

  uint32_t info_va = sab_guest_alloc(580, 4);
  sab_wr32(info_va, 580);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETDEVICEINFO, 1, info_va) == SAB_DI_OK);
  sab_dideviceinstancea info;
  memcpy(&info, SAB_G2H(info_va), sizeof(info));
  SAB_CHECK(info.dwSize == 580);
  SAB_CHECK(info.dwDevType == (SAB_DIDEVTYPE_MOUSE | (2u << 8)));
  SAB_CHECK(strcmp(info.tszInstanceName, "Mouse") == 0);
  SAB_CHECK(sab_guid_equal(&info.guidInstance, &sab_guid_sys_mouse));

  /* The DirectX 3 size (up to guidFFDriver) is also accepted. */
  uint32_t dx3 = (uint32_t)offsetof(sab_dideviceinstancea, guidFFDriver);
  sab_wr32(info_va, dx3);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETDEVICEINFO, 1, info_va) == SAB_DI_OK);
  SAB_CHECK(sab_rd32(info_va) == dx3);
  sab_wr32(info_va, 16);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETDEVICEINFO, 1, info_va) ==
            SAB_DIERR_INVALIDPARAM);

  /* EnumObjects walks the installed data format. */
  SAB_CHECK(set_format(mouse, build_mouse_format()) == SAB_DI_OK);
  uint32_t cb = sab_register_host_fn("test_enum_objects", enum_object_cb, 8);
  g_enum_count = 0;
  g_enum_limit = 1000;
  SAB_CHECK(sab_test_com_call(mouse, DEV_ENUMOBJECTS, 3, cb, 0xCAFE, 0) == SAB_DI_OK);
  SAB_CHECK(g_enum_count == 7);
  SAB_CHECK(g_enum_ref == 0xCAFE);
  SAB_CHECK(g_enum_offsets[0] == 0 && g_enum_offsets[1] == 4 && g_enum_offsets[2] == 8);
  SAB_CHECK(g_enum_offsets[3] == 12 && g_enum_offsets[6] == 15);
  SAB_CHECK(sab_guid_equal(&g_enum_guids[0], &sab_guid_x_axis));
  SAB_CHECK(sab_guid_equal(&g_enum_guids[1], &sab_guid_y_axis));
  SAB_CHECK(sab_guid_equal(&g_enum_guids[2], &sab_guid_z_axis));
  SAB_CHECK(sab_guid_equal(&g_enum_guids[3], &sab_guid_button));

  /* DIENUM_STOP is honored. */
  g_enum_count = 0;
  g_enum_limit = 2;
  SAB_CHECK(sab_test_com_call(mouse, DEV_ENUMOBJECTS, 3, cb, 0, 0) == SAB_DI_OK);
  SAB_CHECK(g_enum_count == 2);

  /* Axis filter only yields the three axes. */
  g_enum_count = 0;
  g_enum_limit = 1000;
  SAB_CHECK(sab_test_com_call(mouse, DEV_ENUMOBJECTS, 3, cb, 0, SAB_DIDFT_AXIS) == SAB_DI_OK);
  SAB_CHECK(g_enum_count == 3);

  /* GetObjectInfo by format offset and by type id. */
  uint32_t oi_va = sab_guest_alloc(316, 4);
  sab_wr32(oi_va, 316);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETOBJECTINFO, 3, oi_va, 8, SAB_DIPH_BYOFFSET) ==
            SAB_DI_OK);
  sab_dideviceobjectinstancea oi;
  memcpy(&oi, SAB_G2H(oi_va), sizeof(oi));
  SAB_CHECK(oi.dwOfs == 8);
  SAB_CHECK(sab_guid_equal(&oi.guidType, &sab_guid_z_axis));
  SAB_CHECK((oi.dwType & SAB_DIDFT_AXIS) == SAB_DIDFT_RELAXIS);

  sab_wr32(oi_va, 292);
  uint32_t button_id = SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(2) | SAB_DIDFT_OPTIONAL;
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETOBJECTINFO, 3, oi_va, button_id, SAB_DIPH_BYID) ==
            SAB_DI_OK);
  memcpy(&oi, SAB_G2H(oi_va), sizeof(oi));
  SAB_CHECK(oi.dwOfs == 14);
  SAB_CHECK(sab_guid_equal(&oi.guidType, &sab_guid_button));

  SAB_CHECK(sab_test_com_call(mouse, DEV_GETOBJECTINFO, 3, oi_va, 0, SAB_DIPH_DEVICE) ==
            SAB_DIERR_INVALIDPARAM);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETOBJECTINFO, 3, oi_va, 99, SAB_DIPH_BYOFFSET) ==
            SAB_DIERR_OBJECTNOTFOUND);

  SAB_CHECK(sab_test_com_call(mouse, DEV_RELEASE, 0) == 0);
}

/* ── Test: mouse ───────────────────────────────────────────────────────── */

static void test_mouse(void) {
  uint32_t mouse = create_device(&sab_guid_sys_mouse, NULL);
  SAB_CHECK(mouse != 0);

  uint32_t caps_va = sab_guest_alloc(44, 4);
  sab_wr32(caps_va, 44);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETCAPABILITIES, 1, caps_va) == SAB_DI_OK);
  SAB_CHECK(sab_rd32(caps_va + 12) == 3);
  SAB_CHECK(sab_rd32(caps_va + 16) == 4);

  SAB_CHECK(set_format(mouse, build_mouse_format()) == SAB_DI_OK);
  SAB_CHECK(set_coop(mouse, 0, SAB_DISCL_EXCLUSIVE | SAB_DISCL_FOREGROUND) == SAB_DI_OK);
  SAB_CHECK(acquire(mouse) == SAB_DI_OK);

  sab_dimousestate ms;
  get_state(mouse, &ms, sizeof(ms));
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.lX == 0 && ms.lY == 0 && ms.lZ == 0);

  ev_motion(10.0f, 5.0f);
  ev_motion(2.0f, -3.0f);
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.lX == 12);
  SAB_CHECK(ms.lY == 2);

  /* GetDeviceState consumes the accumulated displacement. */
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.lX == 0 && ms.lY == 0);

  ev_wheel(1.0f);
  ev_wheel(1.0f);
  ev_wheel(-1.0f);
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.lZ == SAB_WHEEL_DELTA);

  ev_button(SDL_BUTTON_LEFT, true);
  ev_button(SDL_BUTTON_RIGHT, true);
  ev_button(SDL_BUTTON_MIDDLE, true);
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.rgbButtons[0] == 0x80);
  SAB_CHECK(ms.rgbButtons[1] == 0x80);
  SAB_CHECK(ms.rgbButtons[2] == 0x80);
  SAB_CHECK(ms.rgbButtons[3] == 0x00);

  ev_button(SDL_BUTTON_LEFT, false);
  ev_button(SDL_BUTTON_RIGHT, false);
  ev_button(SDL_BUTTON_MIDDLE, false);
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.rgbButtons[0] == 0 && ms.rgbButtons[1] == 0 && ms.rgbButtons[2] == 0);

  /* Buffered mouse data. */
  SAB_CHECK(set_dword_prop(mouse, SAB_DIPROP_BUFFERSIZE, 0, SAB_DIPH_DEVICE, 16) == SAB_DI_OK);
  ev_motion(7.0f, -2.0f);
  ev_button(SDL_BUTTON_LEFT, true);
  struct dod data[16];
  uint32_t hr;
  uint32_t count = get_data(mouse, data, 16, 0, &hr);
  SAB_CHECK(hr == SAB_DI_OK && count == 3);
  SAB_CHECK(data[0].ofs == 0 && (int32_t)data[0].data == 7);
  SAB_CHECK(data[1].ofs == 4 && (int32_t)data[1].data == -2);
  SAB_CHECK(data[2].ofs == 12 && data[2].data == 0x80);
  ev_button(SDL_BUTTON_LEFT, false);

  /* The wheel appears buffered at the Z axis offset. */
  ev_wheel(1.0f);
  count = get_data(mouse, data, 16, 0, &hr);
  SAB_CHECK(hr == SAB_DI_OK && count == 2);
  SAB_CHECK(data[0].ofs == 12 && data[0].data == 0x00); /* left button release */
  SAB_CHECK(data[1].ofs == 8 && (int32_t)data[1].data == SAB_WHEEL_DELTA);

  SAB_CHECK(sab_test_com_call(mouse, DEV_UNACQUIRE, 0) == SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(mouse, DEV_RELEASE, 0) == 0);

  /* A cooperative-level change while acquired also works. */
  uint32_t mouse2 = create_device(&sab_guid_sys_mouse, NULL);
  SAB_CHECK(set_format(mouse2, build_mouse_format()) == SAB_DI_OK);
  SAB_CHECK(acquire(mouse2) == SAB_DI_OK);
  SAB_CHECK(set_coop(mouse2, 0, SAB_DISCL_NONEXCLUSIVE | SAB_DISCL_FOREGROUND) == SAB_DI_OK);
  ev_motion(3.0f, 4.0f);
  get_state(mouse2, &ms, sizeof(ms));
  SAB_CHECK(ms.lX == 3 && ms.lY == 4);
  SAB_CHECK(sab_test_com_call(mouse2, DEV_RELEASE, 0) == 0);
}

/* ── Test: joystick mapping and extras ─────────────────────────────────── */

static struct sab_pad_state make_pad(void) {
  struct sab_pad_state pad;
  memset(&pad, 0, sizeof(pad));
  pad.connected = true;
  return pad;
}

static void test_joystick_helpers(void) {
  SAB_CHECK(sab_joy_configured_deadzone(2500) == 8191);
  SAB_CHECK(sab_joy_configured_deadzone(2000) == 6553);
  SAB_CHECK(sab_joy_configured_deadzone(20000) == 32767);

  SAB_CHECK(sab_joy_apply_deadzone(0, 7849) == 0);
  SAB_CHECK(sab_joy_apply_deadzone(7000, 7849) == 0);
  SAB_CHECK(sab_joy_apply_deadzone(7849, 7849) == 0);
  SAB_CHECK(sab_joy_apply_deadzone(32767, 7849) == 32767);
  SAB_CHECK(sab_joy_apply_deadzone(-32768, 7849) == -32768);

  SAB_CHECK(sab_joy_scale_axis(-32768, -1000, 1000) == -1000);
  SAB_CHECK(sab_joy_scale_axis(32767, -1000, 1000) == 1000);
  SAB_CHECK(sab_joy_scale_axis(0, -1000, 1000) == 0);
  SAB_CHECK(sab_joy_scale_axis(32767, 0, 255) == 254); /* integer centre truncation */

  SAB_CHECK(sab_joy_scale_trigger(0, -1000, 1000) == -1000);
  SAB_CHECK(sab_joy_scale_trigger(255, -1000, 1000) == 1000);
  SAB_CHECK(sab_joy_scale_trigger(128, 0, 255) == 128);

  float carry60 = 0.0f, carry240 = 0.0f;
  int pixels60 = 0, pixels240 = 0;
  for (int i = 0; i < 60; ++i) pixels60 += sab_joy_cursor_pixels(&carry60, 32767, 1.0f / 60.0f);
  for (int i = 0; i < 240; ++i) pixels240 += sab_joy_cursor_pixels(&carry240, 32767, 1.0f / 240.0f);
  SAB_CHECK(pixels60 >= 899 && pixels60 <= 900);
  SAB_CHECK(pixels240 >= 899 && pixels240 <= 900);

  float slow = 0.0f;
  int slow_pixels = 0;
  for (int i = 0; i < 240; ++i) slow_pixels += sab_joy_cursor_pixels(&slow, -3277, 1.0f / 240.0f);
  SAB_CHECK(slow_pixels <= -89 && slow_pixels >= -90);
}

static void test_joystick(void) {
  uint32_t hr;
  struct sab_pad_state pad = make_pad();
  sab_dinput_test_set_pad(&pad, true);

  uint32_t joystick = create_device(&sab_guid_virtual_gamepad, &hr);
  SAB_CHECK(hr == SAB_DI_OK && joystick != 0);
  SAB_CHECK(set_format(joystick, build_joystick_format()) == SAB_DI_OK);
  SAB_CHECK(set_coop(joystick, 0, SAB_DISCL_EXCLUSIVE | SAB_DISCL_BACKGROUND) == SAB_DI_OK);

  /* The game's property sequence, read back again. */
  SAB_CHECK(set_range_prop(joystick, 0, SAB_DIPH_BYOFFSET, -100, 100) == SAB_DI_OK);
  SAB_CHECK(set_range_prop(joystick, 4, SAB_DIPH_BYOFFSET, -100, 100) == SAB_DI_OK);
  SAB_CHECK(set_dword_prop(joystick, SAB_DIPROP_DEADZONE, 0, SAB_DIPH_BYOFFSET, 2000) ==
            SAB_DI_OK);
  SAB_CHECK(set_dword_prop(joystick, SAB_DIPROP_DEADZONE, 4, SAB_DIPH_BYOFFSET, 2000) ==
            SAB_DI_OK);
  int32_t rmin = 0, rmax = 0;
  SAB_CHECK(get_range_prop(joystick, 0, SAB_DIPH_BYOFFSET, &rmin, &rmax) == SAB_DI_OK);
  SAB_CHECK(rmin == -100 && rmax == 100);
  uint32_t deadzone = 0;
  SAB_CHECK(get_dword_prop(joystick, SAB_DIPROP_DEADZONE, 4, SAB_DIPH_BYOFFSET, &deadzone) ==
            SAB_DI_OK);
  SAB_CHECK(deadzone == 2000);
  uint32_t granularity = 0;
  SAB_CHECK(get_dword_prop(joystick, SAB_DIPROP_GRANULARITY, 0, SAB_DIPH_BYOFFSET,
                           &granularity) == SAB_DI_OK);
  SAB_CHECK(granularity == 1);
  SAB_CHECK(set_dword_prop(joystick, SAB_DIPROP_GRANULARITY, 0, SAB_DIPH_BYOFFSET, 1) ==
            SAB_DI_NOEFFECT);

  SAB_CHECK(acquire(joystick) == SAB_DI_OK);

  sab_dijoystate js;
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 0 && js.lY == 0);
  SAB_CHECK(js.rgdwPOV[0] == 0xFFFFFFFFu);
  SAB_CHECK(js.rgdwPOV[3] == 0xFFFFFFFFu);

  /* Full right on the left stick, beyond the 20% deadzone. */
  pad.lx = 32767;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 100);
  SAB_CHECK(js.lY == 0);

  /* Inside the deadzone. */
  pad.lx = 5000;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 0);

  /* DIPROP_SATURATION scales travel around the centre. */
  pad.lx = 32767;
  sab_dinput_test_set_pad(&pad, true);
  SAB_CHECK(set_dword_prop(joystick, SAB_DIPROP_SATURATION, 0, SAB_DIPH_BYOFFSET, 5000) ==
            SAB_DI_OK);
  uint32_t saturation = 0;
  SAB_CHECK(get_dword_prop(joystick, SAB_DIPROP_SATURATION, 0, SAB_DIPH_BYOFFSET, &saturation) ==
            SAB_DI_OK);
  SAB_CHECK(saturation == 5000);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 50);
  SAB_CHECK(set_dword_prop(joystick, SAB_DIPROP_SATURATION, 0, SAB_DIPH_BYOFFSET, 10000) ==
            SAB_DI_OK);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 100);

  /* D-pad overrides the stick and feeds the POV hat. */
  pad.lx = 0;
  pad.buttons = SAB_XBTN_DPAD_UP;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lY == -100);
  SAB_CHECK(js.rgdwPOV[0] == 0);

  pad.buttons = SAB_XBTN_DPAD_UP | SAB_XBTN_DPAD_RIGHT;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 100 && js.lY == -100);
  SAB_CHECK(js.rgdwPOV[0] == 4500);

  pad.buttons = SAB_XBTN_DPAD_LEFT;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == -100);
  SAB_CHECK(js.rgdwPOV[0] == 27000);

  /* Buttons map in the patch's order. */
  pad.buttons = SAB_XBTN_A | SAB_XBTN_Y | SAB_XBTN_LSHOULDER | SAB_XBTN_START;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.rgbButtons[0] == 0x80);
  SAB_CHECK(js.rgbButtons[1] == 0x00);
  SAB_CHECK(js.rgbButtons[3] == 0x80);
  SAB_CHECK(js.rgbButtons[4] == 0x80);
  SAB_CHECK(js.rgbButtons[7] == 0x80);
  SAB_CHECK(js.rgbButtons[2] == 0x00);

  /* Triggers land on Z and Rz at their default -1000..1000 range. */
  pad.buttons = 0;
  pad.left_trigger = 255;
  pad.right_trigger = 255;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lZ == 1000);
  SAB_CHECK(js.lRz == 1000);

  /* Disconnected pad reports a neutral state. */
  sab_dinput_test_set_pad(NULL, false);
  get_state(joystick, &js, sizeof(js));
  SAB_CHECK(js.lX == 0 && js.lY == 0 && js.rgdwPOV[0] == 0xFFFFFFFFu);

  SAB_CHECK(sab_test_com_call(joystick, DEV_RELEASE, 0) == 0);
  sab_dinput_test_clear_pad();
}

static void test_joystick_extras(void) {
  /* A separate keyboard and mouse device observe the patch's injections. */
  uint32_t keyboard = create_device(&sab_guid_sys_keyboard, NULL);
  uint32_t mouse = create_device(&sab_guid_sys_mouse, NULL);
  uint32_t joystick = create_device(&sab_guid_virtual_gamepad, NULL);
  SAB_CHECK(keyboard != 0 && mouse != 0 && joystick != 0);

  SAB_CHECK(set_format(keyboard, build_keyboard_format()) == SAB_DI_OK);
  SAB_CHECK(set_format(mouse, build_mouse_format()) == SAB_DI_OK);
  SAB_CHECK(set_format(joystick, build_joystick_format()) == SAB_DI_OK);
  SAB_CHECK(set_dword_prop(keyboard, SAB_DIPROP_BUFFERSIZE, 0, SAB_DIPH_DEVICE, 16) == SAB_DI_OK);
  SAB_CHECK(acquire(keyboard) == SAB_DI_OK);
  SAB_CHECK(acquire(mouse) == SAB_DI_OK);
  SAB_CHECK(acquire(joystick) == SAB_DI_OK);

  struct sab_pad_state pad = make_pad();
  sab_dinput_test_set_pad(&pad, true);

  /* A sends Space. */
  uint8_t kstate[256];
  pad.buttons = SAB_XBTN_A;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(keyboard, kstate, 256);
  SAB_CHECK(kstate[0x39] == 0x80);
  SAB_CHECK(g_input.synthetic_space);

  struct dod events[16];
  uint32_t hr;
  uint32_t count = get_data(keyboard, events, 16, 0, &hr);
  SAB_CHECK(count >= 1 && events[count - 1].ofs == 0x39 && events[count - 1].data == 0x80);

  /* Start sends Escape, and releasing A releases Space. */
  pad.buttons = SAB_XBTN_START;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(keyboard, kstate, 256);
  SAB_CHECK(kstate[0x39] == 0x00);
  SAB_CHECK(kstate[0x01] == 0x80);

  pad.buttons = 0;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(keyboard, kstate, 256);
  SAB_CHECK(kstate[0x01] == 0x00);

  /* B, X and a pressed right trigger click the left mouse button. */
  sab_dimousestate ms;
  pad.buttons = SAB_XBTN_B;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.rgbButtons[0] == 0x80);
  SAB_CHECK(g_input.synthetic_mouse_left);

  pad.buttons = 0;
  pad.right_trigger = 255;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.rgbButtons[0] == 0x80);

  pad.right_trigger = 0;
  pad.buttons = SAB_XBTN_X;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.rgbButtons[0] == 0x80);

  pad.buttons = 0;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  get_state(mouse, &ms, sizeof(ms));
  SAB_CHECK(ms.rgbButtons[0] == 0x00);

  /* The right stick moves the cursor; poll until a pixel accumulates. */
  pad.rx = 32767;
  pad.ry = 0;
  sab_dinput_test_set_pad(&pad, true);
  int moved = 0;
  for (int i = 0; i < 200 && moved == 0; ++i) {
    get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
    get_state(mouse, &ms, sizeof(ms));
    moved = ms.lX;
    if (moved == 0) SDL_Delay(2);
  }
  SAB_CHECK(moved > 0);

  /* Unacquiring the joystick releases any synthetic input. */
  pad.rx = 0;
  pad.buttons = SAB_XBTN_A;
  sab_dinput_test_set_pad(&pad, true);
  get_state(joystick, &(sab_dijoystate){0}, sizeof(sab_dijoystate));
  SAB_CHECK(g_input.synthetic_space);
  SAB_CHECK(sab_test_com_call(joystick, DEV_UNACQUIRE, 0) == SAB_DI_OK);
  SAB_CHECK(!g_input.synthetic_space);
  SAB_CHECK(g_input.keyboard[0x39] == 0x00);

  sab_dinput_test_clear_pad();
  SAB_CHECK(sab_test_com_call(keyboard, DEV_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(mouse, DEV_RELEASE, 0) == 0);
  SAB_CHECK(sab_test_com_call(joystick, DEV_RELEASE, 0) == 0);
}

/* ── Test: EnumDevices through a guest callback ────────────────────────── */

static uint32_t g_device_enum_count;
static uint32_t g_device_enum_ref;
static uint32_t g_device_enum_stop;
static sab_dideviceinstancea g_device_enum_infos[4];

static void enum_device_cb(void) {
  uint32_t info = ARG(0);
  uint32_t ref = ARG(1);
  sab_dideviceinstancea di;
  memcpy(&di, SAB_G2H(info), sizeof(di));
  if (g_device_enum_count < 4) g_device_enum_infos[g_device_enum_count] = di;
  g_device_enum_ref = ref;
  g_device_enum_count++;
  g_eax = (g_device_enum_stop && g_device_enum_count >= g_device_enum_stop) ? 0u : 1u;
}

static uint32_t g_enum_created_device;
static uint32_t g_enum_created_hr;

/* Mirrors the game's callback: create the device from the reported GUID while
 * the enumeration call is still on the stack, then stop. */
static void enum_create_cb(void) {
  uint32_t info = ARG(0);
  sab_dideviceinstancea di;
  memcpy(&di, SAB_G2H(info), sizeof(di));
  uint32_t out = sab_guest_alloc(4, 4);
  g_enum_created_hr = sab_test_com_call(g_di, DI_CREATEDEVICE, 3, put_guid(&di.guidInstance), out, 0);
  g_enum_created_device = sab_rd32(out);
  g_eax = 0; /* DIENUM_STOP */
}

static void test_enum_devices(void) {
  struct sab_pad_state pad = make_pad();
  sab_dinput_test_set_pad(&pad, true);

  uint32_t cb = sab_register_host_fn("test_enum_devices", enum_device_cb, 8);

  g_device_enum_count = 0;
  g_device_enum_stop = 1;
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, 0, cb, 0x12345678,
                              SAB_DIEDFL_ATTACHEDONLY) == SAB_DI_OK);
  SAB_CHECK(g_device_enum_count == 1);
  SAB_CHECK(g_device_enum_ref == 0x12345678);
  SAB_CHECK(g_device_enum_infos[0].dwSize == 580);
  SAB_CHECK((g_device_enum_infos[0].dwDevType & 0xFF) == SAB_DIDEVTYPE_KEYBOARD);
  SAB_CHECK(strcmp(g_device_enum_infos[0].tszInstanceName, "Keyboard") == 0);
  SAB_CHECK(sab_guid_equal(&g_device_enum_infos[0].guidInstance, &sab_guid_sys_keyboard));

  /* Continue enumerates all three, in keyboard/mouse/joystick order. */
  g_device_enum_count = 0;
  g_device_enum_stop = 0;
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, 0, cb, 0, SAB_DIEDFL_ATTACHEDONLY) ==
            SAB_DI_OK);
  SAB_CHECK(g_device_enum_count == 3);
  SAB_CHECK((g_device_enum_infos[0].dwDevType & 0xFF) == SAB_DIDEVTYPE_KEYBOARD);
  SAB_CHECK((g_device_enum_infos[1].dwDevType & 0xFF) == SAB_DIDEVTYPE_MOUSE);
  SAB_CHECK((g_device_enum_infos[2].dwDevType & 0xFF) == SAB_DIDEVTYPE_JOYSTICK);
  SAB_CHECK(sab_guid_equal(&g_device_enum_infos[2].guidInstance, &sab_guid_virtual_gamepad));
  SAB_CHECK(sab_guid_equal(&g_device_enum_infos[2].guidProduct, &sab_guid_joystick));

  /* Joystick-only enumeration. */
  g_device_enum_count = 0;
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, SAB_DIDEVTYPE_JOYSTICK, cb, 0,
                              SAB_DIEDFL_ATTACHEDONLY) == SAB_DI_OK);
  SAB_CHECK(g_device_enum_count == 1);

  /* Force-feedback filter: none of our devices supports it. */
  g_device_enum_count = 0;
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, SAB_DIDEVTYPE_JOYSTICK, cb, 1,
                              SAB_DIEDFL_ATTACHEDONLY | SAB_DIEDFL_FORCEFEEDBACK) == SAB_DI_OK);
  SAB_CHECK(g_device_enum_count == 0);

  /* A missing callback is invalid. */
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, 0, 0, 0, 0) == SAB_DIERR_INVALIDPARAM);

  /* The game creates the device from inside the enumeration callback. */
  uint32_t create_cb = sab_register_host_fn("test_enum_create", enum_create_cb, 8);
  g_enum_created_device = 0;
  g_enum_created_hr = 0xFFFFFFFFu;
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, SAB_DIDEVTYPE_JOYSTICK, create_cb, 0,
                              SAB_DIEDFL_ATTACHEDONLY) == SAB_DI_OK);
  SAB_CHECK(g_enum_created_hr == SAB_DI_OK && g_enum_created_device != 0);
  uint32_t created_caps = sab_guest_alloc(44, 4);
  sab_wr32(created_caps, 44);
  SAB_CHECK(sab_test_com_call(g_enum_created_device, DEV_GETCAPABILITIES, 1, created_caps) ==
            SAB_DI_OK);
  SAB_CHECK((sab_rd32(created_caps + 8) & 0xFF) == SAB_DIDEVTYPE_JOYSTICK);
  SAB_CHECK(sab_test_com_call(g_enum_created_device, DEV_RELEASE, 0) == 0);

  /* Without a pad the joystick is not attached. */
  sab_dinput_test_set_pad(NULL, false);
  SAB_CHECK(sab_test_com_call(g_di, DI_GETDEVICESTATUS, 1,
                              put_guid(&sab_guid_virtual_gamepad)) == SAB_DI_NOTATTACHED);
  g_device_enum_count = 0;
  SAB_CHECK(sab_test_com_call(g_di, DI_ENUMDEVICES, 4, 0, cb, 0, 1) == SAB_DI_OK);
  SAB_CHECK(g_device_enum_count == 2);

  sab_dinput_test_clear_pad();
}

/* ── Test: misc device methods ─────────────────────────────────────────── */

static void test_misc_device_methods(void) {
  uint32_t mouse = create_device(&sab_guid_sys_mouse, NULL);
  uint8_t scratch[16];
  SAB_CHECK(get_state_hr(mouse, scratch, sizeof(scratch)) == SAB_DIERR_NOTINITIALIZED);
  SAB_CHECK(set_format(mouse, build_mouse_format()) == SAB_DI_OK);
  SAB_CHECK(acquire(mouse) == SAB_DI_OK);

  /* Poll and event notification are harmless no-ops. */
  SAB_CHECK(sab_test_com_call(mouse, DEV_POLL, 0) == SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(mouse, DEV_SETEVENTNOTIFICATION, 1, 0x1234) == SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(mouse, DEV_RUNCONTROLPANEL, 2, 0, 0) == SAB_DI_OK);
  SAB_CHECK(sab_test_com_call(mouse, DEV_INITIALIZE, 3, 0, 0x0700, 0) ==
            SAB_DIERR_ALREADYINITIALIZED);

  /* Force feedback is deliberately unsupported. */
  SAB_CHECK(sab_test_com_call(mouse, DEV_CREATEEFFECT, 4, 0, 0, 0, 0) ==
            SAB_DIERR_UNSUPPORTED);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETFORCEFEEDBACKSTATE, 1, 0) == SAB_DIERR_UNSUPPORTED);
  SAB_CHECK(sab_test_com_call(mouse, DEV_ESCAPE, 1, 0) == SAB_DIERR_UNSUPPORTED);

  /* Bad property headers are rejected. */
  uint32_t bad = sab_guest_alloc(20, 4);
  sab_wr32(bad, 20);
  sab_wr32(bad + 4, 8); /* wrong dwHeaderSize */
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETPROPERTY, 2, SAB_DIPROP_BUFFERSIZE, bad) ==
            SAB_DIERR_INVALIDPARAM);

  /* Keyboard/mouse have no axis properties. */
  uint32_t range_va = sab_guest_alloc(24, 4);
  sab_wr32(range_va, 24);
  sab_wr32(range_va + 4, 16);
  SAB_CHECK(sab_test_com_call(mouse, DEV_GETPROPERTY, 2, SAB_DIPROP_RANGE, range_va) ==
            SAB_DIERR_UNSUPPORTED);

  /* Unsupported properties report DIERR_UNSUPPORTED. */
  SAB_CHECK(set_dword_prop(mouse, 19, 0, SAB_DIPH_DEVICE, 0) == SAB_DIERR_UNSUPPORTED);

  SAB_CHECK(sab_test_com_call(mouse, DEV_RELEASE, 0) == 0);
}

/* ── main ──────────────────────────────────────────────────────────────── */

int main(void) {
  sab_test_init();
  sab_register_dinput();

  uint32_t hr = 0;
  g_di = create_direct_input(SAB_DI_VERSION_7, &hr);
  SAB_CHECK(hr == SAB_DI_OK && g_di != 0);

  test_layouts_and_vtable();
  test_export();
  test_dik_table();
  test_keyboard();
  test_device_info_and_objects();
  test_mouse();
  test_joystick_helpers();
  test_joystick();
  test_joystick_extras();
  test_enum_devices();
  test_misc_device_methods();

  release_all_devices();
  printf("dinput tests passed\n");
  return 0;
}
