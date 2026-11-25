/* Mouse: maps accumulated relative motion and button state into whatever
 * data format the guest installed (c_dfDIMouse or c_dfDIMouse2). */
#include <string.h>

#include "dinput_internal.h"

static void write_u32(uint8_t* out, uint32_t offset, uint32_t value) {
  memcpy(out + offset, &value, sizeof(value));
}

void sab_mouse_fill_state(struct sab_device* d, int32_t dx, int32_t dy, int32_t dz,
                          uint8_t* out) {
  const struct sab_data_format* fmt = &d->fmt;
  memset(out, 0, fmt->size);

  for (uint32_t i = 0; i < fmt->count; ++i) {
    const struct sab_format_object* obj = &fmt->objects[i];
    if (obj->offset >= fmt->size) continue;
    switch (obj->kind) {
      case SAB_FO_X:
        write_u32(out, obj->offset, (uint32_t)dx);
        break;
      case SAB_FO_Y:
        write_u32(out, obj->offset, (uint32_t)dy);
        break;
      case SAB_FO_Z:
        write_u32(out, obj->offset, (uint32_t)dz);
        break;
      case SAB_FO_BUTTON:
        if (obj->instance < sizeof(g_input.mouse_buttons)) {
          out[obj->offset] = g_input.mouse_buttons[obj->instance];
        }
        break;
      default:
        break;
    }
  }
}
