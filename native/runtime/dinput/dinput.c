/* DINPUT.DLL: DirectInputCreateA, the IDirectInputA/2A/7A object, device
 * enumeration and device creation.
 */
#include <string.h>
#include <strings.h>

#include "dinput_internal.h"

#define LOCKED(name)                     \
  static void name##_impl(void);         \
  static void name(void) {               \
    sab_input_lock();                    \
    name##_impl();                       \
    sab_input_unlock();                  \
  }                                      \
  static void name##_impl(void)

/* ── Host object table ─────────────────────────────────────────────────── */

uint32_t sab_object_alloc(enum sab_object_kind kind, int device_index, uint32_t vtable_va) {
  if (vtable_va == 0) return 0;
  for (int i = 0; i < SAB_MAX_OBJECTS; ++i) {
    if (g_objects[i].used) continue;

    uint32_t object = sab_guest_alloc(8, 8);
    if (object == 0) return 0;
    sab_wr32(object, vtable_va);
    sab_wr32(object + 4, (uint32_t)i + 1); /* object slot + 1, never a host pointer */

    g_objects[i].used = true;
    g_objects[i].kind = kind;
    g_objects[i].va = object;
    g_objects[i].refs = 1;
    g_objects[i].device_index = device_index;
    return object;
  }
  return 0;
}

struct sab_object* sab_object_from_this(uint32_t this_va, enum sab_object_kind kind) {
  if (this_va == 0) return NULL;
  uint32_t index = sab_rd32(this_va + 4);
  if (index == 0 || index > SAB_MAX_OBJECTS) return NULL;
  struct sab_object* object = &g_objects[index - 1];
  if (!object->used || object->kind != kind || object->va != this_va) return NULL;
  return object;
}

void sab_object_addref(struct sab_object* object) {
  if (object == NULL || !object->used) return;
  object->refs++;
  if (object->kind == SAB_OBJ_DEVICE && object->device_index >= 0 &&
      object->device_index < SAB_MAX_DEVICES) {
    g_devices[object->device_index].refs = object->refs;
  }
}

void sab_object_release(struct sab_object* object) {
  if (object == NULL || !object->used) return;
  if (object->refs > 0) object->refs--;
  if (object->kind == SAB_OBJ_DEVICE && object->device_index >= 0 &&
      object->device_index < SAB_MAX_DEVICES) {
    g_devices[object->device_index].refs = object->refs;
  }
  if (object->refs > 0) return;

  if (object->kind == SAB_OBJ_DEVICE && object->device_index >= 0 &&
      object->device_index < SAB_MAX_DEVICES) {
    sab_device_destroy(&g_devices[object->device_index]);
  }
  sab_guest_free(object->va);
  memset(object, 0, sizeof(*object));
}

/* ── GUID helpers ──────────────────────────────────────────────────────── */

static bool device_type_from_guid(const sab_guid* guid, enum sab_device_type* type) {
  if (sab_guid_equal(guid, &sab_guid_sys_keyboard)) {
    *type = SAB_DEV_KEYBOARD;
    return true;
  }
  if (sab_guid_equal(guid, &sab_guid_sys_mouse)) {
    *type = SAB_DEV_MOUSE;
    return true;
  }
  if (sab_guid_equal(guid, &sab_guid_virtual_gamepad) || sab_guid_equal(guid, &sab_guid_joystick)) {
    *type = SAB_DEV_JOYSTICK;
    return true;
  }
  return false;
}

static bool device_iid_supported(const sab_guid* guid) {
  return sab_guid_equal(guid, &sab_iid_iunknown) ||
         sab_guid_equal(guid, &sab_iid_idirectinputdevice_a) ||
         sab_guid_equal(guid, &sab_iid_idirectinputdevice2_a) ||
         sab_guid_equal(guid, &sab_iid_idirectinputdevice7_a);
}

/* ── Device enumeration ────────────────────────────────────────────────── */

static const char* device_instance_name(enum sab_device_type type) {
  switch (type) {
    case SAB_DEV_KEYBOARD:
      return "Keyboard";
    case SAB_DEV_MOUSE:
      return "Mouse";
    case SAB_DEV_JOYSTICK:
      return sab_joystick_name();
  }
  return "";
}

static uint32_t enumerate_one(enum sab_device_type type, uint32_t callback, uint32_t ref,
                              uint32_t buffer) {
  sab_dideviceinstancea info;
  sab_device_instance_info(type, &info, (uint32_t)sizeof(info));
  memcpy(SAB_G2H(buffer), &info, sizeof(info));
  uint32_t args[2] = {buffer, ref};
  return sab_call_guest(callback, 2, args);
}

/* ── IDirectInput object ───────────────────────────────────────────────── */

static struct sab_object* this_dinput(uint32_t* object_va) {
  struct sab_object* object = sab_object_from_this(ARG(0), SAB_OBJ_DINPUT);
  if (object_va != NULL) *object_va = ARG(0);
  return object;
}

LOCKED(di_QueryInterface) {
  uint32_t this_va = ARG(0);
  uint32_t riid = ARG(1);
  uint32_t ppv = ARG(2);

  struct sab_object* object = sab_object_from_this(this_va, SAB_OBJ_DINPUT);
  if (object == NULL || ppv == 0) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (riid == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_guid guid;
  memcpy(&guid, SAB_G2H(riid), sizeof(guid));
  bool supported = sab_guid_equal(&guid, &sab_iid_iunknown) ||
                   sab_guid_equal(&guid, &sab_iid_idirectinput_a) ||
                   sab_guid_equal(&guid, &sab_iid_idirectinput2_a) ||
                   sab_guid_equal(&guid, &sab_iid_idirectinput7_a);
  if (!supported) {
    sab_wr32(ppv, 0);
    g_eax = SAB_DIERR_NOINTERFACE;
    return;
  }

  sab_object_addref(object);
  sab_wr32(ppv, this_va);
  g_eax = SAB_DI_OK;
}

LOCKED(di_AddRef) {
  struct sab_object* object = this_dinput(NULL);
  if (object == NULL) {
    g_eax = 0;
    return;
  }
  sab_object_addref(object);
  g_eax = (uint32_t)object->refs;
}

LOCKED(di_Release) {
  struct sab_object* object = this_dinput(NULL);
  if (object == NULL) {
    g_eax = 0;
    return;
  }
  int remaining = object->refs - 1;
  sab_object_release(object);
  g_eax = (uint32_t)(remaining > 0 ? remaining : 0);
}

LOCKED(di_CreateDevice) {
  uint32_t guid_va = ARG(1);
  uint32_t ppdevice = ARG(2);
  uint32_t outer = ARG(3);

  if (this_dinput(NULL) == NULL || ppdevice == 0) {
    g_eax = SAB_E_POINTER;
    return;
  }
  sab_wr32(ppdevice, 0);
  if (outer != 0) {
    g_eax = SAB_DIERR_NOAGGREGATION;
    return;
  }
  if (guid_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_guid guid;
  memcpy(&guid, SAB_G2H(guid_va), sizeof(guid));
  enum sab_device_type type;
  if (!device_type_from_guid(&guid, &type)) {
    g_eax = SAB_DIERR_DEVICENOTREG;
    return;
  }

  uint32_t device = sab_device_object_create(type);
  if (device == 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  sab_wr32(ppdevice, device);
  g_eax = SAB_DI_OK;
}

LOCKED(di_EnumDevices) {
  uint32_t dev_type = ARG(1);
  uint32_t callback = ARG(2);
  uint32_t ref = ARG(3);
  uint32_t flags = ARG(4);

  if (this_dinput(NULL) == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (callback == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  /* None of the SDL-backed devices implements force feedback. */
  if ((flags & SAB_DIEDFL_FORCEFEEDBACK) != 0) {
    g_eax = SAB_DI_OK;
    return;
  }

  sab_joystick_refresh();

  uint32_t category = dev_type & 0xFFu;
  bool all = category == 0;
  uint32_t buffer = sab_guest_alloc((uint32_t)sizeof(sab_dideviceinstancea), 4);
  if (buffer == 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }

  /* The Windows patch lists the SDL gamepad as the primary joystick and
   * hides native DirectInput joysticks; keyboard and mouse follow. */
  uint32_t result = SAB_DIENUM_CONTINUE;
  if ((all || category == SAB_DIDEVTYPE_KEYBOARD)) {
    result = enumerate_one(SAB_DEV_KEYBOARD, callback, ref, buffer);
  }
  if (result != SAB_DIENUM_STOP && (all || category == SAB_DIDEVTYPE_MOUSE)) {
    result = enumerate_one(SAB_DEV_MOUSE, callback, ref, buffer);
  }
  if (result != SAB_DIENUM_STOP && (all || category == SAB_DIDEVTYPE_JOYSTICK) &&
      sab_joystick_connected()) {
    result = enumerate_one(SAB_DEV_JOYSTICK, callback, ref, buffer);
  }

  sab_guest_free(buffer);
  (void)result;
  g_eax = SAB_DI_OK;
}

LOCKED(di_GetDeviceStatus) {
  uint32_t guid_va = ARG(1);
  if (this_dinput(NULL) == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (guid_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_guid guid;
  memcpy(&guid, SAB_G2H(guid_va), sizeof(guid));
  enum sab_device_type type;
  if (!device_type_from_guid(&guid, &type)) {
    g_eax = SAB_DIERR_NOTFOUND;
    return;
  }
  if (type == SAB_DEV_JOYSTICK) {
    sab_joystick_refresh();
    g_eax = sab_joystick_connected() ? SAB_DI_OK : SAB_DI_NOTATTACHED;
    return;
  }
  g_eax = SAB_DI_OK;
}

LOCKED(di_RunControlPanel) {
  if (this_dinput(NULL) == NULL) {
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

LOCKED(di_Initialize) {
  if (this_dinput(NULL) == NULL) {
    g_eax = SAB_E_POINTER;
    return;
  }
  g_eax = SAB_DIERR_ALREADYINITIALIZED;
}

LOCKED(di_FindDevice) {
  uint32_t class_va = ARG(1);
  uint32_t name_va = ARG(2);
  uint32_t out_va = ARG(3);

  if (this_dinput(NULL) == NULL || out_va == 0) {
    g_eax = SAB_E_POINTER;
    return;
  }
  if (class_va == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_guid guid;
  memcpy(&guid, SAB_G2H(class_va), sizeof(guid));
  enum sab_device_type type;
  if (!device_type_from_guid(&guid, &type)) {
    g_eax = SAB_DIERR_DEVICENOTREG;
    return;
  }

  const char* wanted = name_va != 0 ? (const char*)SAB_G2H(name_va) : "";
  const char* name = device_instance_name(type);
  if (wanted[0] != '\0' && strcasecmp(wanted, name) != 0) {
    g_eax = SAB_DIERR_DEVICENOTREG;
    return;
  }

  sab_guid instance;
  switch (type) {
    case SAB_DEV_KEYBOARD:
      instance = sab_guid_sys_keyboard;
      break;
    case SAB_DEV_MOUSE:
      instance = sab_guid_sys_mouse;
      break;
    default:
      instance = sab_guid_virtual_gamepad;
      break;
  }
  memcpy(SAB_G2H(out_va), &instance, sizeof(instance));
  g_eax = SAB_DI_OK;
}

LOCKED(di_CreateDeviceEx) {
  uint32_t guid_va = ARG(1);
  uint32_t riid = ARG(2);
  uint32_t ppv = ARG(3);
  uint32_t outer = ARG(4);

  if (this_dinput(NULL) == NULL || ppv == 0) {
    g_eax = SAB_E_POINTER;
    return;
  }
  sab_wr32(ppv, 0);
  if (outer != 0) {
    g_eax = SAB_DIERR_NOAGGREGATION;
    return;
  }
  if (guid_va == 0 || riid == 0) {
    g_eax = SAB_DIERR_INVALIDPARAM;
    return;
  }

  sab_guid iid;
  memcpy(&iid, SAB_G2H(riid), sizeof(iid));
  if (!device_iid_supported(&iid)) {
    g_eax = SAB_DIERR_NOINTERFACE;
    return;
  }

  sab_guid guid;
  memcpy(&guid, SAB_G2H(guid_va), sizeof(guid));
  enum sab_device_type type;
  if (!device_type_from_guid(&guid, &type)) {
    g_eax = SAB_DIERR_DEVICENOTREG;
    return;
  }

  uint32_t device = sab_device_object_create(type);
  if (device == 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  sab_wr32(ppv, device);
  g_eax = SAB_DI_OK;
}

/* ── Vtable ────────────────────────────────────────────────────────────── */

static const struct sab_com_method dinput_methods[10] = {
    {"IDirectInputA::QueryInterface", di_QueryInterface, 12},
    {"IDirectInputA::AddRef", di_AddRef, 4},
    {"IDirectInputA::Release", di_Release, 4},
    {"IDirectInputA::CreateDevice", di_CreateDevice, 16},
    {"IDirectInputA::EnumDevices", di_EnumDevices, 20},
    {"IDirectInputA::GetDeviceStatus", di_GetDeviceStatus, 8},
    {"IDirectInputA::RunControlPanel", di_RunControlPanel, 12},
    {"IDirectInputA::Initialize", di_Initialize, 12},
    {"IDirectInput2A::FindDevice", di_FindDevice, 16},
    {"IDirectInput7A::CreateDeviceEx", di_CreateDeviceEx, 20},
};

static uint32_t dinput_vtable(void) {
  static uint32_t vtable;
  if (vtable != 0) return vtable;

  uint32_t va = sab_guest_alloc((uint32_t)(sizeof(dinput_methods) / sizeof(dinput_methods[0]) * 4), 4);
  if (va == 0) return 0;
  for (size_t i = 0; i < sizeof(dinput_methods) / sizeof(dinput_methods[0]); ++i) {
    sab_wr32(va + 4 * (uint32_t)i, sab_register_host_fn(dinput_methods[i].name,
                                                         dinput_methods[i].fn,
                                                         dinput_methods[i].arg_bytes));
  }
  vtable = va;
  return vtable;
}

/* ── Export ────────────────────────────────────────────────────────────── */

static void bridge_directinput_create_a(void) {
  uint32_t version = ARG(1);
  uint32_t ppdi = ARG(2);
  uint32_t outer = ARG(3);

  sab_input_lock();
  sab_input_global_init();

  if (ppdi == 0) {
    sab_input_unlock();
    g_eax = SAB_E_POINTER;
    return;
  }
  sab_wr32(ppdi, 0);

  if (outer != 0) {
    sab_input_unlock();
    g_eax = SAB_DIERR_NOAGGREGATION;
    return;
  }
  if (version > SAB_DI_VERSION_7) {
    sab_input_unlock();
    g_eax = SAB_DIERR_BETADIRECTINPUTVERSION;
    return;
  }
  if (version < SAB_DI_VERSION_3) {
    sab_input_unlock();
    g_eax = SAB_DIERR_OLDDIRECTINPUTVERSION;
    return;
  }

  uint32_t object = sab_object_alloc(SAB_OBJ_DINPUT, -1, dinput_vtable());
  sab_input_unlock();
  if (object == 0) {
    g_eax = SAB_E_OUTOFMEMORY;
    return;
  }
  sab_wr32(ppdi, object);
  g_eax = SAB_DI_OK;
}

static const struct sab_export dinput_exports[] = {
    {"DINPUT.DLL", "DirectInputCreateA", 0, bridge_directinput_create_a, 16},
};

void sab_register_dinput(void) {
  sab_input_global_init();
  sab_register_exports(dinput_exports, sizeof(dinput_exports) / sizeof(dinput_exports[0]));
}
