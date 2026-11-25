/* Test-only stand-in for runtime/ddraw's surface implementation.
 * Unit tests link this instead of a real ddraw; it keeps a CPU pixel copy
 * and, when an offscreen GL 3.3 context can be created, a GL texture/FBO. */
#ifndef SAB_D3D_TEST_FAKE_GFX_H
#define SAB_D3D_TEST_FAKE_GFX_H

#include <stdbool.h>
#include <stdint.h>

#include "sab/gfx.h"

/* Returns false when no GL 3.3 context can be created; callers then exit 77. */
bool fake_gfx_init(void);
void fake_gfx_shutdown(void);

struct sab_surface* fake_surface_add(uint32_t iface_va,
                                     enum sab_surface_kind kind,
                                     enum sab_pixel_format format,
                                     uint32_t width, uint32_t height);

/* Reads a pixel from the CPU copy (after sab_surface_download). */
void fake_surface_read_rgba(const struct sab_surface* s, uint32_t x, uint32_t y,
                            uint8_t out[4]);

#endif /* SAB_D3D_TEST_FAKE_GFX_H */
