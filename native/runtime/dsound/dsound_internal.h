/* Internals of the DirectSound module that its unit tests inspect. Not a
 * contract header: other modules must not include it. */
#ifndef SAB_DSOUND_INTERNAL_H
#define SAB_DSOUND_INTERNAL_H

#include <stddef.h>

#include "sab/guest.h"

/* COM method tables in exact DirectX 7 vtable order. The tests assert the
 * order and the argument byte counts, which is the whole guest ABI. */
extern const struct sab_com_method sab_ds_methods_dsound[];
extern const size_t sab_ds_methods_dsound_count;
extern const struct sab_com_method sab_ds_methods_dsound8[];
extern const size_t sab_ds_methods_dsound8_count;
extern const struct sab_com_method sab_ds_methods_buffer[];
extern const size_t sab_ds_methods_buffer_count;
extern const struct sab_com_method sab_ds_methods_3dbuffer[];
extern const size_t sab_ds_methods_3dbuffer_count;
extern const struct sab_com_method sab_ds_methods_listener[];
extern const size_t sab_ds_methods_listener_count;
extern const struct sab_com_method sab_ds_methods_notify[];
extern const size_t sab_ds_methods_notify_count;

#endif
