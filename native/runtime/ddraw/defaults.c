/* Weak fallbacks for the window contract normally provided by runtime/user32.
 * They keep ddraw linkable and testable before user32 lands; user32's strong
 * definitions override these at the final link. */
#include <stddef.h>
#include <stdint.h>

#include "sab/gfx.h"

__attribute__((weak)) SDL_Window* sab_main_window(void) { return NULL; }

__attribute__((weak)) uint32_t sab_main_hwnd(void) { return 0x00010001u; }

__attribute__((weak)) void sab_pump_events(void) {}
