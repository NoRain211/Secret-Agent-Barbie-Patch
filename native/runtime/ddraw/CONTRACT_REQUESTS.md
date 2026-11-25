# Contract requests from runtime/ddraw

## 1. `sab_surface_from_dc` (needed by runtime/user32 GDI)

`IDirectDrawSurface7::GetDC` must hand the game a DC, and the game passes that
DC to GDI32 (`TextOutW`, `GdiFlush`, ...). user32's GDI text/DIB renderer needs
to resolve the DC back to the DirectDraw surface whose `pixels` it must draw
into (guest VA, pitch, format, width, height). ddraw implements the mapping
today, but the declaration belongs in the shared graphics contract.

Proposed addition to `runtime/include/sab/gfx.h`, next to
`sab_surface_from_guest`:

```c
/* Maps an HDC returned by IDirectDrawSurface7::GetDC (or one passed back by
 * the game) to its surface, or NULL when the DC is not a DirectDraw DC.
 * runtime/user32 uses this to draw GDI text into the surface's guest pixels;
 * the surface remains owned by ddraw. */
struct sab_surface* sab_surface_from_dc(uint32_t dc);
```

ddraw already exports this symbol (returning `&struct sab_surface`), so user32
can call it as soon as the declaration lands; no ddraw change is needed.

DDraw DC handles start at `0x00DC0001`; user32 must not allocate GDI DC
handles in that range so lookups stay unambiguous.

## 2. Window flag requirement (informational)

`runtime/ddraw` creates its OpenGL 3.3 core context lazily from
`sab_main_window()`. user32 must create the main SDL window with
`SDL_WINDOW_OPENGL` (as DESIGN.md says). No declaration change is requested.
