/* IDirectInputDeviceA/2A/7A implementation.
 *
 * One device object type serves all three interface revisions: the vtable
 * always has the 27 IDirectInputDevice7A entries, so QueryInterface can hand
 * out any view of the same object (the guest only calls the entries that
 * belong to the interface level it asked for).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dinput_internal.h"

/* Every COM method takes the module lock; the mutex is recursive because
 * guest enumeration callbacks may call back into DirectInput. */
#define LOCKED(name)                     \
  static void name##_impl(void);         \
  static void name(void) {               \
    sab_input_lock();                    \
    name##_impl();                       \
    sab_input_unlock();                  \
  }                                      \
  static void name##_impl(void)

/* ── Object helpers ────────────────────────────────────────────────────── */

static struct sab_device* this_device(void) {
  struct sab_object* o = sab_object_from_this(ARG(0), SAB_OBJ_DEVICE);
  if (o == NULL) return NULL;
  if (o->device_index < 0 || o->device_index >= SAB_MAX_DEVICES) return NULL;
  struct sab_device* d = &g_devices[o->device_index];
  return d->used ? d : NULL;
}

/* ── Buffer ────────────────────────────────────────────────────────────── */

void sab_device_buffer_reset(struct sab_device* d) {
  d->buffer_head = 0;
  d->buffer_count = 0;
  d->overflow = false;
}

void sab_device_buffer_event(struct sab_device* d, uint32_t ofs, uint32_t data,
                             uint32_t timestamp) {
  if (!d->used || !d->acquired || !d->has_format) return;
  if (d->buffer_capacity == 0 || d->buffer == NULL) return;
  if (d->buffer_count >= d->buffer_capacity) {
    d->overflow = true;
    return;
  }
  uint32_t index = (d->buffer_head + d->buffer_count) % d->buffer_capacity;
  d->buffer[index].ofs = ofs;
  d->buffer[index].data = data;
  d->buffer[index].timestamp = timestamp;
  d->buffer[index].sequence = g_input.sequence++;
  d->buffer_count++;
}

/* Finds the format offset of the first object of `kind` (and instance, when
 * `check_instance` is set). Returns UINT32_MAX when the format has none. */
static uint32_t format_offset(const struct sab_data_format* fmt, uint8_t kind,
                              uint8_t instance, bool check_instance) {
  for (uint32_t i = 0; i < fmt->count; ++i) {
    const struct sab_format_object* obj = &fmt->objects[i];
    if (obj->kind != kind) continue;
    if (check_instance && obj->instance != instance) continue;
    return obj->offset;
  }
  return UINT32_MAX;
}

void sab_keyboard_emit(uint32_t dik, uint8_t value, uint32_t timestamp) {
  for (int i = 0; i < SAB_MAX_DEVICES; ++i) {
    struct sab_device* d = &g_devices[i];
    if (!d->used || d->type != SAB_DEV_KEYBOARD || !d->acquired || !d->has_format) continue;
    uint32_t ofs = format_offset(&d->fmt, SAB_FO_KEY, (uint8_t)dik, true);
    if (ofs == UINT32_MAX) continue;
    sab_device_buffer_event(d, ofs, value, timestamp);
  }
}

void sab_mouse_emit_motion(int32_t dx, int32_t dy, int32_t dz, bool has_xy, bool has_z,
                           uint32_t timestamp) {
  for (int i = 0; i < SAB_MAX_DEVICES; ++i) {
    struct sab_device* d = &g_devices[i];
    if (!d->used || d->type != SAB_DEV_MOUSE || !d->acquired || !d->has_format) continue;
    if (has_xy) {
      d->rel_x += dx;
      d->rel_y += dy;
      if (dx != 0) {
        uint32_t ofs = format_offset(&d->fmt, SAB_FO_X, 0, false);
        if (ofs != UINT32_MAX) sab_device_buffer_event(d, ofs, (uint32_t)dx, timestamp);
      }
      if (dy != 0) {
        uint32_t ofs = format_offset(&d->fmt, SAB_FO_Y, 0, false);
        if (ofs != UINT32_MAX) sab_device_buffer_event(d, ofs, (uint32_t)dy, timestamp);
      }
    }
    if (has_z && dz != 0) {
      d->rel_z += dz;
      uint32_t ofs = format_offset(&d->fmt, SAB_FO_Z, 0, false);
      if (ofs != UINT32_MAX) sab_device_buffer_event(d, ofs, (uint32_t)dz, timestamp);
    }
  }
}

void sab_mouse_emit_button(uint32_t index, bool down, uint32_t timestamp) {
  for (int i = 0; i < SAB_MAX_DEVICES; ++i) {
    struct sab_device* d = &g_devices[i];
    if (!d->used || d->type != SAB_DEV_MOUSE || !d->acquired || !d->has_format) continue;
    uint32_t ofs = format_offset(&d->fmt, SAB_FO_BUTTON, (uint8_t)index, true);
    if (ofs == UINT32_MAX) continue;
    sab_device_buffer_event(d, ofs, down ? 0x80u : 0u, timestamp);
  }
}

/* ── Data format parsing ───────────────────────────────────────────────── */

static bool read_guest_guid(uint32_t va, sab_guid* out) {
  if (va == 0) return false;
  memcpy(out, SAB_G2H(va), sizeof(*out));
  return true;
}

void sab_device_parse_format(const sab_didat_format* df, struct sab_data_format* fmt) {
  memset(fmt, 0, sizeof(*fmt));
  fmt->size = df->dwDataSize;

  uint32_t count = df->dwNumObjs;
  if (count > SAB_MAX_FORMAT_OBJECTS) count = SAB_MAX_FORMAT_OBJECTS;

  uint32_t axis_seq = 0, pov_seq = 0, button_seq = 0, slider_seq = 0;

  for (uint32_t i = 0; i < count; ++i) {
    sab_diobject_dataformat od;
    memcpy(&od, SAB_G2H(df->rgodf + i * (uint32_t)sizeof(od)), sizeof(od));
    if (od.dwOfs >= fmt->size) continue;
    if (od.dwType & SAB_DIDFT_NODATA) continue;

    uint32_t low_type = SAB_DIDFT_GETTYPE(od.dwType);
    uint16_t instance = SAB_DIDFT_GETINSTANCE(od.dwType);
    bool any_instance = instance == 0xFFFF;

    sab_guid guid;
    bool has_guid = read_guest_guid(od.pguid, &guid);

    uint8_t kind = SAB_FO_NONE;
    uint8_t obj_instance = 0;

    if (has_guid) {
      if (sab_guid_equal(&guid, &sab_guid_key)) {
        kind = SAB_FO_KEY;
        obj_instance = any_instance ? (uint8_t)i : (uint8_t)instance;
      } else if (sab_guid_equal(&guid, &sab_guid_x_axis)) {
        kind = SAB_FO_X;
      } else if (sab_guid_equal(&guid, &sab_guid_y_axis)) {
        kind = SAB_FO_Y;
      } else if (sab_guid_equal(&guid, &sab_guid_z_axis)) {
        kind = SAB_FO_Z;
      } else if (sab_guid_equal(&guid, &sab_guid_rx_axis)) {
        kind = SAB_FO_RX;
      } else if (sab_guid_equal(&guid, &sab_guid_ry_axis)) {
        kind = SAB_FO_RY;
      } else if (sab_guid_equal(&guid, &sab_guid_rz_axis)) {
        kind = SAB_FO_RZ;
      } else if (sab_guid_equal(&guid, &sab_guid_slider)) {
        kind = (any_instance ? slider_seq : instance) == 0 ? SAB_FO_SLIDER0 : SAB_FO_SLIDER1;
        obj_instance = any_instance ? (uint8_t)slider_seq : (uint8_t)instance;
        slider_seq++;
      } else if (sab_guid_equal(&guid, &sab_guid_pov)) {
        kind = SAB_FO_POV;
        obj_instance = any_instance ? (uint8_t)pov_seq : (uint8_t)instance;
        pov_seq++;
      } else if (sab_guid_equal(&guid, &sab_guid_button)) {
        kind = SAB_FO_BUTTON;
        obj_instance = any_instance ? (uint8_t)button_seq : (uint8_t)instance;
        button_seq++;
      }
    } else {
      if ((low_type & SAB_DIDFT_AXIS) == SAB_DIDFT_AXIS) {
        switch (any_instance ? axis_seq : instance) {
          case 0:
            kind = SAB_FO_X;
            break;
          case 1:
            kind = SAB_FO_Y;
            break;
          case 2:
            kind = SAB_FO_Z;
            break;
          case 3:
            kind = SAB_FO_RX;
            break;
          case 4:
            kind = SAB_FO_RY;
            break;
          case 5:
            kind = SAB_FO_RZ;
            break;
          default:
            kind = SAB_FO_NONE;
            break;
        }
        obj_instance = (uint8_t)(any_instance ? axis_seq : instance);
        axis_seq++;
      } else if ((low_type & SAB_DIDFT_BUTTON) != 0) {
        kind = SAB_FO_BUTTON;
        obj_instance = any_instance ? (uint8_t)button_seq : (uint8_t)instance;
        button_seq++;
      } else if ((low_type & SAB_DIDFT_POV) != 0) {
        kind = SAB_FO_POV;
        obj_instance = any_instance ? (uint8_t)pov_seq : (uint8_t)instance;
        pov_seq++;
      }
    }

    if (kind == SAB_FO_NONE) continue;

    struct sab_format_object* out = &fmt->objects[fmt->count++];
    out->kind = kind;
    out->instance = obj_instance;
    out->relative = (od.dwType & SAB_DIDFT_RELAXIS) != 0;
    out->offset = od.dwOfs;
    out->type = od.dwType;
  }
}

/* ── Device creation and destruction ───────────────────────────────────── */

static void reset_axis_config(struct sab_axis_config* axis) {
  axis->range_min = -1000;
  axis->range_max = 1000;
  axis->deadzone = 0;
  axis->saturation = 10000;
}

uint32_t sab_device_object_create(enum sab_device_type type) {
  int slot = -1;
  for (int i = 0; i < SAB_MAX_DEVICES; ++i) {
    if (!g_devices[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) return 0;

  struct sab_device* d = &g_devices[slot];
  memset(d, 0, sizeof(*d));
  d->used = true;
  d->type = type;
  d->axis_mode = SAB_DIPROPAXISMODE_ABS;
  for (int i = 0; i < SAB_JOY_AXES; ++i) reset_axis_config(&d->axes[i]);

  uint32_t object = sab_object_alloc(SAB_OBJ_DEVICE, slot, sab_dinput_device_vtable());
  if (object == 0) {
    memset(d, 0, sizeof(*d));
    return 0;
  }
  d->object_va = object;
  d->refs = 1;
  return object;
}

void sab_device_destroy(struct sab_device* d) {
  if (!d->used) return;
  free(d->buffer);
  d->buffer = NULL;
  d->buffer_capacity = 0;
  if (d->relative_mode_set) {
    SDL_Window* window = sab_main_window();
    if (window != NULL) SDL_SetWindowRelativeMouseMode(window, false);
    d->relative_mode_set = false;
  }
  if (d->type == SAB_DEV_JOYSTICK) sab_joystick_release();
  memset(d, 0, sizeof(*d));
}

/* ── Object descriptions (EnumObjects / GetObjectInfo) ─────────────────── */

struct object_desc {
  const sab_guid* guid;
  uint32_t ofs;
  uint32_t type;
  uint32_t flags;
  char name[40];
};

static const sab_guid* kind_guid(uint8_t kind) {
  switch (kind) {
    case SAB_FO_KEY:
      return &sab_guid_key;
    case SAB_FO_X:
      return &sab_guid_x_axis;
    case SAB_FO_Y:
      return &sab_guid_y_axis;
    case SAB_FO_Z:
      return &sab_guid_z_axis;
    case SAB_FO_RX:
      return &sab_guid_rx_axis;
    case SAB_FO_RY:
      return &sab_guid_ry_axis;
    case SAB_FO_RZ:
      return &sab_guid_rz_axis;
    case SAB_FO_SLIDER0:
    case SAB_FO_SLIDER1:
      return &sab_guid_slider;
    case SAB_FO_POV:
      return &sab_guid_pov;
    case SAB_FO_BUTTON:
      return &sab_guid_button;
    default:
      return &sab_guid_button;
  }
}

static void kind_name(uint8_t kind, uint8_t instance, char* out, size_t out_size) {
  switch (kind) {
    case SAB_FO_KEY:
      snprintf(out, out_size, "Key %u", instance);
      break;
    case SAB_FO_X:
      snprintf(out, out_size, "X Axis");
      break;
    case SAB_FO_Y:
      snprintf(out, out_size, "Y Axis");
      break;
    case SAB_FO_Z:
      snprintf(out, out_size, "Z Axis");
      break;
    case SAB_FO_RX:
      snprintf(out, out_size, "X Rotation");
      break;
    case SAB_FO_RY:
      snprintf(out, out_size, "Y Rotation");
      break;
    case SAB_FO_RZ:
      snprintf(out, out_size, "Z Rotation");
      break;
    case SAB_FO_SLIDER0:
      snprintf(out, out_size, "Slider 0");
      break;
    case SAB_FO_SLIDER1:
      snprintf(out, out_size, "Slider 1");
      break;
    case SAB_FO_POV:
      snprintf(out, out_size, "Hat Switch");
      break;
    case SAB_FO_BUTTON: {
      static const char* const pad_names[SAB_PAD_BUTTONS] = {"A",     "B",     "X",    "Y",
                                                             "LB",    "RB",    "Back", "Start",
                                                             "LS",    "RS"};
      if (instance < SAB_PAD_BUTTONS) {
        snprintf(out, out_size, "%s", pad_names[instance]);
      } else {
        snprintf(out, out_size, "Button %u", instance);
      }
      break;
    }
    default:
      snprintf(out, out_size, "Object");
      break;
  }
}

static bool is_axis_kind(uint8_t kind) {
  return kind >= SAB_FO_X && kind <= SAB_FO_SLIDER1;
}

static void fill_desc_from_object(const struct sab_format_object* obj, struct object_desc* desc) {
  memset(desc, 0, sizeof(*desc));
  desc->guid = kind_guid(obj->kind);
  desc->ofs = obj->offset;
  if (obj->type != 0) {
    desc->type = obj->type;
  } else if (obj->kind == SAB_FO_KEY) {
    desc->type = SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(obj->instance) | SAB_DIDFT_OPTIONAL;
  } else if (is_axis_kind(obj->kind)) {
    desc->type = SAB_DIDFT_ABSAXIS | SAB_DIDFT_MAKEINSTANCE(obj->instance) | SAB_DIDFT_OPTIONAL;
  } else if (obj->kind == SAB_FO_POV) {
    desc->type = SAB_DIDFT_POV | SAB_DIDFT_MAKEINSTANCE(obj->instance);
  } else {
    desc->type = SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(obj->instance);
  }
  if (is_axis_kind(obj->kind)) desc->flags = SAB_DIDOI_ASPECTPOSITION;
  kind_name(obj->kind, obj->instance, desc->name, sizeof(desc->name));
}

/* Native object tables used before SetDataFormat, and for devices that have
 * no format installed. */
static uint32_t native_object_count(struct sab_device* d) {
  switch (d->type) {
    case SAB_DEV_KEYBOARD:
      return 256;
    case SAB_DEV_MOUSE:
      return 7;
    case SAB_DEV_JOYSTICK:
      return SAB_JOY_AXES + 1 + SAB_PAD_BUTTONS;
  }
  return 0;
}

static bool native_object_at(struct sab_device* d, uint32_t index, struct object_desc* desc) {
  memset(desc, 0, sizeof(*desc));
  switch (d->type) {
    case SAB_DEV_KEYBOARD: {
      if (index >= 256) return false;
      desc->guid = &sab_guid_key;
      desc->ofs = index;
      desc->type = SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(index) | SAB_DIDFT_OPTIONAL;
      kind_name(SAB_FO_KEY, (uint8_t)index, desc->name, sizeof(desc->name));
      return true;
    }
    case SAB_DEV_MOUSE: {
      static const uint8_t kinds[7] = {SAB_FO_X,   SAB_FO_Y,   SAB_FO_Z,    SAB_FO_BUTTON,
                                       SAB_FO_BUTTON, SAB_FO_BUTTON, SAB_FO_BUTTON};
      if (index >= 7) return false;
      uint8_t kind = kinds[index];
      desc->guid = kind_guid(kind);
      if (index == 0) desc->ofs = 0;
      else if (index == 1) desc->ofs = 4;
      else if (index == 2) desc->ofs = 8;
      else desc->ofs = 12 + (index - 3);
      if (is_axis_kind(kind)) {
        desc->type = SAB_DIDFT_RELAXIS | SAB_DIDFT_MAKEINSTANCE(index) | SAB_DIDFT_OPTIONAL;
        desc->flags = SAB_DIDOI_ASPECTPOSITION;
        kind_name(kind, (uint8_t)index, desc->name, sizeof(desc->name));
      } else {
        desc->type = SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(index - 3) | SAB_DIDFT_OPTIONAL;
        kind_name(SAB_FO_BUTTON, (uint8_t)(index - 3), desc->name, sizeof(desc->name));
      }
      return true;
    }
    case SAB_DEV_JOYSTICK: {
      static const uint8_t axes[SAB_JOY_AXES] = {SAB_FO_X, SAB_FO_Y,  SAB_FO_Z,
                                                 SAB_FO_RX, SAB_FO_RY, SAB_FO_RZ};
      if (index < SAB_JOY_AXES) {
        desc->guid = kind_guid(axes[index]);
        desc->ofs = index * 4;
        desc->type = SAB_DIDFT_ABSAXIS | SAB_DIDFT_MAKEINSTANCE(index) | SAB_DIDFT_OPTIONAL;
        desc->flags = SAB_DIDOI_ASPECTPOSITION;
        kind_name(axes[index], (uint8_t)index, desc->name, sizeof(desc->name));
        return true;
      }
      if (index == SAB_JOY_AXES) {
        desc->guid = &sab_guid_pov;
        desc->ofs = 32;
        desc->type = SAB_DIDFT_POV | SAB_DIDFT_MAKEINSTANCE(0);
        kind_name(SAB_FO_POV, 0, desc->name, sizeof(desc->name));
        return true;
      }
      uint32_t button = index - (SAB_JOY_AXES + 1);
      if (button >= SAB_PAD_BUTTONS) return false;
      desc->guid = &sab_guid_button;
      desc->ofs = 48 + button;
      desc->type = SAB_DIDFT_PSHBUTTON | SAB_DIDFT_MAKEINSTANCE(button) | SAB_DIDFT_OPTIONAL;
      kind_name(SAB_FO_BUTTON, (uint8_t)button, desc->name, sizeof(desc->name));
      return true;
    }
  }
  return false;
}

static uint32_t describe_count(struct sab_device* d) {
  return d->has_format ? d->fmt.count : native_object_count(d);
}

static bool describe_object_at(struct sab_device* d, uint32_t index, struct object_desc* desc) {
  if (d->has_format) {
    if (index >= d->fmt.count) return false;
    fill_desc_from_object(&d->fmt.objects[index], desc);
    return true;
  }
  return native_object_at(d, index, desc);
}

static void write_object_instance(uint32_t va, uint32_t size, const struct object_desc* desc) {
  struct sab_dideviceobjectinstancea oi;
  memset(&oi, 0, sizeof(oi));
  oi.dwSize = size;
  if (desc->guid != NULL) oi.guidType = *desc->guid;
  oi.dwOfs = desc->ofs;
  oi.dwType = desc->type;
  oi.dwFlags = desc->flags;
  snprintf(oi.tszName, sizeof(oi.tszName), "%s", desc->name);
  uint32_t copy = size < sizeof(oi) ? size : (uint32_t)sizeof(oi);
  memcpy(SAB_G2H(va), &oi, copy);
}

/* ── Capabilities and device info ──────────────────────────────────────── */

static uint32_t device_dev_type(enum sab_device_type type) {
  switch (type) {
    case SAB_DEV_KEYBOARD:
      return SAB_DIDEVTYPE_KEYBOARD | (SAB_DI8DEVTYPE_SUBTYPE_KEYBOARD_PCENH << 8);
    case SAB_DEV_MOUSE:
      return SAB_DIDEVTYPE_MOUSE | (SAB_DI8DEVTYPE_SUBTYPE_MOUSE_TRADITIONAL << 8);
    case SAB_DEV_JOYSTICK:
      return SAB_DIDEVTYPE_JOYSTICK | (SAB_DI8DEVTYPE_SUBTYPE_JOYSTICK_GAMEPAD << 8);
  }
  return 0;
}

static void device_object_counts(struct sab_device* d, uint32_t* axes, uint32_t* buttons,
                                 uint32_t* povs) {
  switch (d->type) {
    case SAB_DEV_KEYBOARD:
      *axes = 0;
      *buttons = 256;
      *povs = 0;
      break;
    case SAB_DEV_MOUSE:
      *axes = 3;
      *buttons = 4;
      *povs = 0;
      break;
    case SAB_DEV_JOYSTICK:
      *axes = SAB_JOY_AXES;
      *buttons = SAB_PAD_BUTTONS;
      *povs = 1;
      break;
  }
}

void sab_device_instance_info(enum sab_device_type type, sab_dideviceinstancea* di,
                              uint32_t size) {
  memset(di, 0, sizeof(*di));
  di->dwSize = size;
  di->dwDevType = device_dev_type(type);

  switch (type) {
    case SAB_DEV_KEYBOARD:
      di->guidInstance = sab_guid_sys_keyboard;
      di->guidProduct = sab_guid_sys_keyboard;
      snprintf(di->tszInstanceName, sizeof(di->tszInstanceName), "Keyboard");
      snprintf(di->tszProductName, sizeof(di->tszProductName), "Keyboard");
      break;
    case SAB_DEV_MOUSE:
      di->guidInstance = sab_guid_sys_mouse;
      di->guidProduct = sab_guid_sys_mouse;
      snprintf(di->tszInstanceName, sizeof(di->tszInstanceName), "Mouse");
      snprintf(di->tszProductName, sizeof(di->tszProductName), "Mouse");
      break;
    case SAB_DEV_JOYSTICK:
      di->guidInstance = sab_guid_virtual_gamepad;
      di->guidProduct = sab_guid_joystick;
      snprintf(di->tszInstanceName, sizeof(di->tszInstanceName), "%s", sab_joystick_name());
      snprintf(di->tszProductName, sizeof(di->tszProductName), "%s", sab_joystick_name());
      break;
  }
}

/* ── Properties ────────────────────────────────────────────────────────── */

static int kind_axis_index(uint8_t kind) {
  if (kind >= SAB_FO_X && kind <= SAB_FO_RZ) return kind - SAB_FO_X;
  return -1;
}

static int axis_index_from_offset(struct sab_device* d, uint32_t ofs) {
  for (uint32_t i = 0; i < d->fmt.count; ++i) {
    const struct sab_format_object* obj = &d->fmt.objects[i];
    if (obj->offset != ofs) continue;
    int axis = kind_axis_index(obj->kind);
    if (axis >= 0) return axis;
  }
  return -1;
}

static int axis_index_from_id(struct sab_device* d, uint32_t id) {
  for (uint32_t i = 0; i < d->fmt.count; ++i) {
    const struct sab_format_object* obj = &d->fmt.objects[i];
    if ((obj->type & ~SAB_DIDFT_OPTIONAL) != (id & ~SAB_DIDFT_OPTIONAL)) continue;
    int axis = kind_axis_index(obj->kind);
    if (axis >= 0) return axis;
  }
  return -1;
}

static int axis_index_from_prop(struct sab_device* d, const sab_dipropheader* h) {
  if (h->dwHow == SAB_DIPH_BYOFFSET) return axis_index_from_offset(d, h->dwObj);
  if (h->dwHow == SAB_DIPH_BYID) return axis_index_from_id(d, h->dwObj);
  return -1;
}

static bool read_prop_header(uint32_t va, sab_dipropheader* h, uint32_t min_size) {
  if (va == 0) return false;
  memcpy(h, SAB_G2H(va), sizeof(*h));
  return h->dwHeaderSize == sizeof(sab_dipropheader) && h->dwSize >= min_size;
}

static bool prop_is_device(const sab_dipropheader* h) { return h->dwHow == SAB_DIPH_DEVICE; }

static bool read_prop_dword(uint32_t va, sab_dipropdword* dw) {
  if (!read_prop_header(va, &dw->diph, sizeof(*dw)) || dw->diph.dwSize < sizeof(*dw)) return false;
  memcpy(dw, SAB_G2H(va), sizeof(*dw));
  return true;
}

static bool read_prop_range(uint32_t va, sab_diproprange* pr) {
  if (!read_prop_header(va, &pr->diph, sizeof(*pr)) || pr->diph.dwSize < sizeof(*pr)) return false;
  memcpy(pr, SAB_G2H(va), sizeof(*pr));
  return true;
}

/* ── Device methods ────────────────────────────────────────────────────── */

LOCKED(dev_QueryInterface) {
  uint32_t this_va = ARG(0);
  uint32_t riid = ARG(1);
  uint32_t ppv = ARG(2);

  struct sab_object* o = sab_object_from_this(this_va, SAB_OBJ_DEVICE);
  if (o == NULL || ppv == 0) {
    g_eax = SAB_E_POINTER;
    return;
  }

  sab_guid guid;
  if (riid == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }
  memcpy(&guid, SAB_G2H(riid), sizeof(guid));

  bool supported = sab_guid_equal(&guid, &sab_iid_iunknown) ||
                   sab_guid_equal(&guid, &sab_iid_idirectinputdevice_a) ||
                   sab_guid_equal(&guid, &sab_iid_idirectinputdevice2_a) ||
                   sab_guid_equal(&guid, &sab_iid_idirectinputdevice7_a);
  if (!supported) {
    sab_wr32(ppv, 0);
    g_eax = SAB_DIERR_NOINTERFACE;
    return;
  }

  sab_object_addref(o);
  sab_wr32(ppv, this_va);
  g_eax = SAB_DI_OK;
}

LOCKED(dev_AddRef) {
  struct sab_object* o = sab_object_from_this(ARG(0), SAB_OBJ_DEVICE);
  if (o == NULL) {
    g_eax = 0;
    return;
  }
  sab_object_addref(o);
  g_eax = (uint32_t)o->refs;
}

LOCKED(dev_Release) {
  struct sab_object* o = sab_object_from_this(ARG(0), SAB_OBJ_DEVICE);
  if (o == NULL) {
    g_eax = 0;
    return;
  }
  int remaining = o->refs - 1;
  sab_object_release(o);
  g_eax = (uint32_t)(remaining > 0 ? remaining : 0);
}

LOCKED(dev_GetCapabilities) {
  struct sab_device* d = this_device();
  uint32_t caps_va = ARG(1);
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (caps_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint32_t size = sab_rd32(caps_va);
  if (size != 24 && size != sizeof(sab_didevcaps)) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_didevcaps caps;
  memset(&caps, 0, sizeof(caps));
  caps.dwSize = size;
  caps.dwFlags = SAB_DIDC_ATTACHED;
  caps.dwDevType = device_dev_type(d->type);
  device_object_counts(d, &caps.dwAxes, &caps.dwButtons, &caps.dwPOVs);

  uint32_t copy = size < sizeof(caps) ? size : (uint32_t)sizeof(caps);
  memcpy(SAB_G2H(caps_va), &caps, copy);
  g_eax = SAB_DI_OK;
}

LOCKED(dev_EnumObjects) {
  struct sab_device* d = this_device();
  uint32_t callback = ARG(1);
  uint32_t ref = ARG(2);
  uint32_t flags = ARG(3);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (callback == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint32_t buffer = sab_guest_alloc((uint32_t)sizeof(sab_dideviceobjectinstancea), 4);
  if (buffer == 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }

  uint32_t count = describe_count(d);
  for (uint32_t i = 0; i < count; ++i) {
    struct object_desc desc;
    if (!describe_object_at(d, i, &desc)) continue;
    if (flags != 0 && (flags & SAB_DIDFT_GETTYPE(desc.type)) == 0) continue;
    write_object_instance(buffer, (uint32_t)sizeof(sab_dideviceobjectinstancea), &desc);
    uint32_t args[2] = {buffer, ref};
    uint32_t result = sab_call_guest(callback, 2, args);
    if (result == SAB_DIENUM_STOP) break;
  }

  sab_guest_free(buffer);
  g_eax = SAB_DI_OK;
}

LOCKED(dev_GetProperty) {
  struct sab_device* d = this_device();
  uint32_t prop = ARG(1);
  uint32_t header_va = ARG(2);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (prop == 0 || header_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }
  if (prop == SAB_DIPROP_BUFFERSIZE) {
    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw)) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    dw.dwData = d->buffer_capacity;
    memcpy(SAB_G2H(header_va), &dw, sizeof(dw));
    g_eax = SAB_DI_OK;
    return;
  }

  if (prop == SAB_DIPROP_AXISMODE) {
    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw) || !prop_is_device(&dw.diph)) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    dw.dwData = d->axis_mode;
    memcpy(SAB_G2H(header_va), &dw, sizeof(dw));
    g_eax = SAB_DI_OK;
    return;
  }

  if (prop == SAB_DIPROP_GRANULARITY) {
    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw)) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    int axis = axis_index_from_prop(d, &dw.diph);
    dw.dwData = axis >= 0 ? 1u : 0u;
    memcpy(SAB_G2H(header_va), &dw, sizeof(dw));
    g_eax = SAB_DI_OK;
    return;
  }

  if (prop == SAB_DIPROP_RANGE || prop == SAB_DIPROP_DEADZONE ||
      prop == SAB_DIPROP_SATURATION) {
    if (d->type != SAB_DEV_JOYSTICK) {
      g_eax = SAB_DIERR_UNSUPPORTED;
      return;
    }
    int axis = -1;
    if (prop == SAB_DIPROP_RANGE) {
      sab_diproprange pr;
      if (!read_prop_range(header_va, &pr)) {
        g_eax = SAB_DIERR_INVALIDPARAM;
        return;
      }
      axis = prop_is_device(&pr.diph) ? 0 : axis_index_from_prop(d, &pr.diph);
      if (axis < 0) {
        g_eax = SAB_DIERR_INVALIDPARAM;
        return;
      }
      pr.lMin = d->axes[axis].range_min;
      pr.lMax = d->axes[axis].range_max;
      memcpy(SAB_G2H(header_va), &pr, sizeof(pr));
      g_eax = SAB_DI_OK;
      return;
    }

    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw)) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    axis = prop_is_device(&dw.diph) ? 0 : axis_index_from_prop(d, &dw.diph);
    if (axis < 0) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    dw.dwData = prop == SAB_DIPROP_DEADZONE ? d->axes[axis].deadzone : d->axes[axis].saturation;
    memcpy(SAB_G2H(header_va), &dw, sizeof(dw));
    g_eax = SAB_DI_OK;
    return;
  }

  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_SetProperty) {
  struct sab_device* d = this_device();
  uint32_t prop = ARG(1);
  uint32_t header_va = ARG(2);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (prop == 0 || header_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }
  if (prop == SAB_DIPROP_BUFFERSIZE) {
    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw) || !prop_is_device(&dw.diph)) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    uint32_t count = dw.dwData;
    if (count > SAB_MAX_BUFFER_EVENTS) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    if (count > 0) {
      struct sab_buffer_event* buffer =
          realloc(d->buffer, (size_t)count * sizeof(*buffer));
      if (buffer == NULL) {
        g_eax = SAB_E_OUTOFMEMORY;
        return;
      }
      d->buffer = buffer;
    } else {
      free(d->buffer);
      d->buffer = NULL;
    }
    d->buffer_capacity = count;
    sab_device_buffer_reset(d);
    g_eax = SAB_DI_OK;
    return;
  }

  if (prop == SAB_DIPROP_AXISMODE) {
    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw) || !prop_is_device(&dw.diph) ||
        dw.dwData > SAB_DIPROPAXISMODE_REL) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    d->axis_mode = dw.dwData;
    d->prev_joy_valid = false;
    g_eax = SAB_DI_OK;
    return;
  }

  if (prop == SAB_DIPROP_GRANULARITY) {
    g_eax = SAB_DI_NOEFFECT;
    return;
  }

  if (prop == SAB_DIPROP_RANGE || prop == SAB_DIPROP_DEADZONE ||
      prop == SAB_DIPROP_SATURATION) {
    if (d->type != SAB_DEV_JOYSTICK) {
      g_eax = SAB_DIERR_UNSUPPORTED;
      return;
    }

    if (prop == SAB_DIPROP_RANGE) {
      sab_diproprange pr;
      if (!read_prop_range(header_va, &pr) || pr.lMin >= pr.lMax) {
        g_eax = SAB_DIERR_INVALIDPARAM;
        return;
      }
      if (prop_is_device(&pr.diph)) {
        for (int i = 0; i < SAB_JOY_AXES; ++i) {
          d->axes[i].range_min = pr.lMin;
          d->axes[i].range_max = pr.lMax;
        }
        g_eax = SAB_DI_OK;
        return;
      }
      int axis = axis_index_from_prop(d, &pr.diph);
      if (axis < 0) {
        g_eax = SAB_DIERR_INVALIDPARAM;
        return;
      }
      d->axes[axis].range_min = pr.lMin;
      d->axes[axis].range_max = pr.lMax;
      g_eax = SAB_DI_OK;
      return;
    }

    sab_dipropdword dw;
    if (!read_prop_dword(header_va, &dw) || dw.dwData > 10000) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    if (prop_is_device(&dw.diph)) {
      for (int i = 0; i < SAB_JOY_AXES; ++i) {
        if (prop == SAB_DIPROP_DEADZONE) d->axes[i].deadzone = dw.dwData;
        else d->axes[i].saturation = dw.dwData;
      }
      g_eax = SAB_DI_OK;
      return;
    }
    int axis = axis_index_from_prop(d, &dw.diph);
    if (axis < 0) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    if (prop == SAB_DIPROP_DEADZONE) d->axes[axis].deadzone = dw.dwData;
    else d->axes[axis].saturation = dw.dwData;
    g_eax = SAB_DI_OK;
    return;
  }

  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_Acquire) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (!d->has_format) {
    g_eax = SAB_DIERR_NOTINITIALIZED;
    return;
  }
  if (d->acquired) {
    g_eax = SAB_DI_NOEFFECT;
    return;
  }

  d->acquired = true;
  d->rel_x = d->rel_y = d->rel_z = 0;
  sab_device_buffer_reset(d);
  if (d->type == SAB_DEV_JOYSTICK) {
    sab_joystick_refresh();
  }
  if (d->type == SAB_DEV_MOUSE && (d->coop_flags & SAB_DISCL_EXCLUSIVE) != 0) {
    SDL_Window* window = sab_main_window();
    if (window != NULL) {
      SDL_SetWindowRelativeMouseMode(window, true);
      d->relative_mode_set = true;
    }
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_Unacquire) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (!d->acquired) {
    g_eax = SAB_DI_NOEFFECT;
    return;
  }

  d->acquired = false;
  d->rel_x = d->rel_y = d->rel_z = 0;
  sab_device_buffer_reset(d);
  if (d->relative_mode_set) {
    SDL_Window* window = sab_main_window();
    if (window != NULL) SDL_SetWindowRelativeMouseMode(window, false);
    d->relative_mode_set = false;
  }
  if (d->type == SAB_DEV_JOYSTICK) sab_joystick_release();
  g_eax = SAB_DI_OK;
}

LOCKED(dev_GetDeviceState) {
  struct sab_device* d = this_device();
  uint32_t cb = ARG(1);
  uint32_t data_va = ARG(2);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (!d->has_format) {
    g_eax = SAB_DIERR_NOTINITIALIZED;
    return;
  }
  if (!d->acquired) {
    g_eax = SAB_DIERR_NOTACQUIRED;
    return;
  }
  if (data_va == 0 || cb == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint8_t state[SAB_MAX_DATA_SIZE];
  uint32_t need = d->fmt.size < SAB_MAX_DATA_SIZE ? d->fmt.size : SAB_MAX_DATA_SIZE;
  memset(state, 0, need);

  switch (d->type) {
    case SAB_DEV_KEYBOARD:
      sab_keyboard_fill_state(&d->fmt, state);
      break;
    case SAB_DEV_MOUSE: {
      int32_t dx = d->rel_x, dy = d->rel_y, dz = d->rel_z;
      d->rel_x = d->rel_y = d->rel_z = 0;
      sab_mouse_fill_state(d, dx, dy, dz, state);
      break;
    }
    case SAB_DEV_JOYSTICK:
      sab_joystick_refresh();
      sab_joystick_poll_extras();
      sab_joystick_fill_state(d, state);
      break;
  }

  uint32_t copy = cb < need ? cb : need;
  memcpy(SAB_G2H(data_va), state, copy);
  if (cb > copy) memset(SAB_G2H(data_va) + copy, 0, cb - copy);
  g_eax = SAB_DI_OK;
}

LOCKED(dev_GetDeviceData) {
  struct sab_device* d = this_device();
  uint32_t cb = ARG(1);
  uint32_t data_va = ARG(2);
  uint32_t count_va = ARG(3);
  uint32_t flags = ARG(4);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (!d->has_format) {
    g_eax = SAB_DIERR_NOTINITIALIZED;
    return;
  }
  if (!d->acquired) {
    g_eax = SAB_DIERR_NOTACQUIRED;
    return;
  }
  if (count_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }
  if (cb != sizeof(sab_dideviceobjectdata)) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint32_t wanted = sab_rd32(count_va);

  if (data_va == 0) {
    /* Report the pending count without consuming anything. */
    sab_wr32(count_va, wanted < d->buffer_count ? wanted : d->buffer_count);
    g_eax = SAB_DI_OK;
    return;
  }

  if (d->buffer_capacity == 0 || d->buffer == NULL) {
    sab_wr32(count_va, 0);
    g_eax = SAB_DIERR_NOTBUFFERED;
    return;
  }

  uint32_t n = wanted < d->buffer_count ? wanted : d->buffer_count;
  uint8_t* out = SAB_G2H(data_va);
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t index = (d->buffer_head + i) % d->buffer_capacity;
    sab_dideviceobjectdata entry;
    entry.dwOfs = d->buffer[index].ofs;
    entry.dwData = d->buffer[index].data;
    entry.dwTimeStamp = d->buffer[index].timestamp;
    entry.dwSequence = d->buffer[index].sequence;
    memcpy(out + i * sizeof(entry), &entry, sizeof(entry));
  }

  if ((flags & SAB_DIGDD_PEEK) == 0) {
    d->buffer_head = (d->buffer_head + n) % d->buffer_capacity;
    d->buffer_count -= n;
  }

  sab_wr32(count_va, n);

  uint32_t result = SAB_DI_OK;
  if (d->overflow) {
    result = SAB_DI_BUFFEROVERFLOW;
    if ((flags & SAB_DIGDD_PEEK) == 0) d->overflow = false;
  }
  g_eax = result;
}

LOCKED(dev_SetDataFormat) {
  struct sab_device* d = this_device();
  uint32_t format_va = ARG(1);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (format_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_didat_format df;
  memcpy(&df, SAB_G2H(format_va), sizeof(df));
  if (df.dwSize != sizeof(sab_didat_format) ||
      df.dwObjSize != sizeof(sab_diobject_dataformat) || df.dwNumObjs == 0 ||
      df.rgodf == 0 || df.dwDataSize == 0 || df.dwDataSize > SAB_MAX_DATA_SIZE) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  /* Validate every object's offset up front so a malformed format cannot make
   * a later GetDeviceState poke outside the caller's buffer. */
  uint32_t count = df.dwNumObjs;
  if (count > SAB_MAX_FORMAT_OBJECTS) count = SAB_MAX_FORMAT_OBJECTS;
  for (uint32_t i = 0; i < count; ++i) {
    sab_diobject_dataformat od;
    memcpy(&od, SAB_G2H(df.rgodf + i * (uint32_t)sizeof(od)), sizeof(od));
    if (od.dwOfs >= df.dwDataSize) {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
  }

  sab_device_parse_format(&df, &d->fmt);
  d->has_format = true;
  d->rel_x = d->rel_y = d->rel_z = 0;
  d->prev_joy_valid = false;
  sab_device_buffer_reset(d);
  g_eax = SAB_DI_OK;
}

LOCKED(dev_SetEventNotification) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  d->event_handle = ARG(1);
  if (d->event_handle != 0) {
    static bool logged;
    if (!logged) {
      logged = true;
      sab_log("dinput: SetEventNotification(%08x) recorded; events are not signalled",
              d->event_handle);
    }
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_SetCooperativeLevel) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  d->hwnd = ARG(1);
  d->coop_flags = ARG(2);

  if (d->type == SAB_DEV_MOUSE) {
    bool want_relative = d->acquired && (d->coop_flags & SAB_DISCL_EXCLUSIVE) != 0;
    SDL_Window* window = sab_main_window();
    if (window != NULL && want_relative != d->relative_mode_set) {
      SDL_SetWindowRelativeMouseMode(window, want_relative);
      d->relative_mode_set = want_relative;
    }
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_GetObjectInfo) {
  struct sab_device* d = this_device();
  uint32_t info_va = ARG(1);
  uint32_t obj = ARG(2);
  uint32_t how = ARG(3);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (info_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint32_t size = sab_rd32(info_va);
  if (size != sizeof(sab_dideviceobjectinstancea) &&
      size != offsetof(sab_dideviceobjectinstancea, dwFFMaxForce)) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint32_t count = describe_count(d);
  for (uint32_t i = 0; i < count; ++i) {
    struct object_desc desc;
    if (!describe_object_at(d, i, &desc)) continue;
    bool match = false;
    if (how == SAB_DIPH_BYOFFSET) {
      match = desc.ofs == obj;
    } else if (how == SAB_DIPH_BYID) {
      match = (desc.type & ~SAB_DIDFT_OPTIONAL) == (obj & ~SAB_DIDFT_OPTIONAL);
    } else {
      g_eax = SAB_DIERR_INVALIDPARAM;
      return;
    }
    if (!match) continue;
    write_object_instance(info_va, size, &desc);
    g_eax = SAB_DI_OK;
    return;
  }

  g_eax = SAB_DIERR_OBJECTNOTFOUND;
}

LOCKED(dev_GetDeviceInfo) {
  struct sab_device* d = this_device();
  uint32_t info_va = ARG(1);

  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (info_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  uint32_t size = sab_rd32(info_va);
  if (size != sizeof(sab_dideviceinstancea) &&
      size != offsetof(sab_dideviceinstancea, guidFFDriver)) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_dideviceinstancea info;
  sab_device_instance_info(d->type, &info, size);
  uint32_t copy = size < sizeof(info) ? size : (uint32_t)sizeof(info);
  memcpy(SAB_G2H(info_va), &info, copy);
  g_eax = SAB_DI_OK;
}

LOCKED(dev_RunControlPanel) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  static bool logged;
  if (!logged) {
    logged = true;
    sab_log("dinput: RunControlPanel ignored (no configuration UI)");
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_Initialize) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_ALREADYINITIALIZED;
}

/* ── Force feedback: unsupported ───────────────────────────────────────── */

LOCKED(dev_CreateEffect) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  uint32_t out = ARG(3);
  if (out != 0) sab_wr32(out, 0);
  sab_unimplemented("IDirectInputDevice7A::CreateEffect (no force feedback)");
  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_EnumEffects) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_GetEffectInfo) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_GetForceFeedbackState) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  uint32_t out = ARG(1);
  if (out != 0) sab_wr32(out, 0);
  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_SendForceFeedbackCommand) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_EnumCreatedEffectObjects) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_Escape) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_Poll) {
  struct sab_device* d = this_device();
  if (d == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (!d->has_format) {
    g_eax = SAB_DIERR_NOTINITIALIZED;
    return;
  }
  if (!d->acquired) {
    g_eax = SAB_DIERR_NOTACQUIRED;
    return;
  }
  if (d->type == SAB_DEV_JOYSTICK) {
    sab_joystick_refresh();
    sab_joystick_poll_extras();
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_SendDeviceData) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_UNSUPPORTED;
}

LOCKED(dev_EnumEffectsInFile) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DI_OK;
}

LOCKED(dev_WriteEffectToFile) {
  if (this_device() == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_UNSUPPORTED;
}

/* ── Vtable ────────────────────────────────────────────────────────────── */

static const struct sab_com_method device_methods[27] = {
    {"IDirectInputDeviceA::QueryInterface", dev_QueryInterface, 12},
    {"IDirectInputDeviceA::AddRef", dev_AddRef, 4},
    {"IDirectInputDeviceA::Release", dev_Release, 4},
    {"IDirectInputDeviceA::GetCapabilities", dev_GetCapabilities, 8},
    {"IDirectInputDeviceA::EnumObjects", dev_EnumObjects, 16},
    {"IDirectInputDeviceA::GetProperty", dev_GetProperty, 12},
    {"IDirectInputDeviceA::SetProperty", dev_SetProperty, 12},
    {"IDirectInputDeviceA::Acquire", dev_Acquire, 4},
    {"IDirectInputDeviceA::Unacquire", dev_Unacquire, 4},
    {"IDirectInputDeviceA::GetDeviceState", dev_GetDeviceState, 12},
    {"IDirectInputDeviceA::GetDeviceData", dev_GetDeviceData, 20},
    {"IDirectInputDeviceA::SetDataFormat", dev_SetDataFormat, 8},
    {"IDirectInputDeviceA::SetEventNotification", dev_SetEventNotification, 8},
    {"IDirectInputDeviceA::SetCooperativeLevel", dev_SetCooperativeLevel, 12},
    {"IDirectInputDeviceA::GetObjectInfo", dev_GetObjectInfo, 16},
    {"IDirectInputDeviceA::GetDeviceInfo", dev_GetDeviceInfo, 8},
    {"IDirectInputDeviceA::RunControlPanel", dev_RunControlPanel, 12},
    {"IDirectInputDeviceA::Initialize", dev_Initialize, 16},
    {"IDirectInputDevice2A::CreateEffect", dev_CreateEffect, 20},
    {"IDirectInputDevice2A::EnumEffects", dev_EnumEffects, 16},
    {"IDirectInputDevice2A::GetEffectInfo", dev_GetEffectInfo, 12},
    {"IDirectInputDevice2A::GetForceFeedbackState", dev_GetForceFeedbackState, 8},
    {"IDirectInputDevice2A::SendForceFeedbackCommand", dev_SendForceFeedbackCommand, 8},
    {"IDirectInputDevice2A::EnumCreatedEffectObjects", dev_EnumCreatedEffectObjects, 16},
    {"IDirectInputDevice2A::Escape", dev_Escape, 8},
    {"IDirectInputDevice2A::Poll", dev_Poll, 4},
    {"IDirectInputDevice2A::SendDeviceData", dev_SendDeviceData, 20},
};

/* IDirectInputDevice7A adds EnumEffectsInFile and WriteEffectToFile. */
static const struct sab_com_method device7_methods[2] = {
    {"IDirectInputDevice7A::EnumEffectsInFile", dev_EnumEffectsInFile, 20},
    {"IDirectInputDevice7A::WriteEffectToFile", dev_WriteEffectToFile, 20},
};

uint32_t sab_dinput_device_vtable(void) {
  static uint32_t vtable;
  if (vtable != 0) return vtable;

  uint32_t va = sab_guest_alloc((uint32_t)((27 + 2) * 4), 4);
  if (va == 0) return 0;
  for (size_t i = 0; i < sizeof(device_methods) / sizeof(device_methods[0]); ++i) {
    sab_wr32(va + 4 * (uint32_t)i, sab_register_host_fn(device_methods[i].name,
                                                         device_methods[i].fn,
                                                         device_methods[i].arg_bytes));
  }
  for (size_t i = 0; i < sizeof(device7_methods) / sizeof(device7_methods[0]); ++i) {
    sab_wr32(va + 4 * (uint32_t)(27 + i), sab_register_host_fn(device7_methods[i].name,
                                                                device7_methods[i].fn,
                                                                device7_methods[i].arg_bytes));
  }
  vtable = va;
  return vtable;
}

