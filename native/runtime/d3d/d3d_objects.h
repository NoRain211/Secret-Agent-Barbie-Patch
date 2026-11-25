/* Guest-object creation and method tables for Direct3D 7. */
#ifndef SAB_D3D_OBJECTS_H
#define SAB_D3D_OBJECTS_H

#include <stddef.h>
#include <stdint.h>

#include "sab/guest.h"

/* Creates an IDirect3D7 for the given IDirectDraw7 guest object. */
uint32_t d3d7_create(uint32_t ddraw_object_va);

/* Method tables, in vtable order, for tests and for sab_com_new. */
const struct sab_com_method* d3d7_method_table(size_t* count);
const struct sab_com_method* d3d_device_method_table(size_t* count);
const struct sab_com_method* d3d_vb_method_table(size_t* count);

#endif /* SAB_D3D_OBJECTS_H */
