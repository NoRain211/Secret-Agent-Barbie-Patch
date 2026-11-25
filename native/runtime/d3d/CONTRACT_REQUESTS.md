# Contract requests / integration assumptions

The d3d module only edits `native/runtime/d3d/`. These are the points where
the contract headers or ddraw's implementation need to agree with us. We
code against the current headers and the local shim; nothing here blocks the
build.

## 1. `guest.h`: the `sab_register_d3d` comment is stale

`native/runtime/include/sab/guest.h` currently says:

```c
void sab_register_d3d(void);      /* no exports; Direct3D7 is reached via IDirectDraw7::QueryInterface */
```

The integration contract requires the export below, so we register it. We
propose updating the comment (no declaration change):

```c
/* Registers SAB_D3D!CreateDirect3D7, which ddraw calls from
 * IDirectDraw7::QueryInterface(IID_IDirect3D7). */
void sab_register_d3d(void);
```

The export is:

```c
struct sab_export {
  "SAB_D3D", "CreateDirect3D7", 0, create_direct3d7_bridge, 8
};
/* CreateDirect3D7(IDirectDraw7 *ddraw, IDirect3D7 **out); ARG(0)/ARG(1)
 * are guest VAs; on success *out receives the IDirect3D7 guest VA and
 * g_eax = S_OK. */
```

## 2. `gfx.h`: surface orientation and render-target binding

We assume the following, which the test-only `tests/fake_gfx.c` implements:

* A `sab_surface`'s CPU `pixels` are top-down: row 0 is the top row.
* `sab_surface_upload` creates a GL texture whose texel row 0 is that same
  top row (i.e. `glTexImage2D` with the CPU rows in order).
* `sab_surface_download` flips GL's bottom-up `glReadPixels` rows back into
  the top-down CPU copy.
* ddraw's presentation flips V when sampling that texture to the window.
* `sab_surface_bind_render_target` binds an FBO and attaches
  `surface->attached_z` as the depth (and, for Z24S8, stencil) attachment.

d3d compensates by putting `glViewport`'s origin at
`surface_height - viewport.y - viewport.height`, so D3D's top-down viewport
rows land in texture row 0. If ddraw uses the opposite convention, the
viewport-Y line in `d3d_gl.c` must change. We would like a one-line comment
in `gfx.h` stating the convention, for example:

```c
/* CPU pixels and GL texture row 0 are the top row.  d3d therefore renders
 * with a vertically flipped glViewport origin. */
```

`GetRenderTarget`/`SetRenderTarget`/`SetTexture` also require that the
surface's guest COM object has `IUnknown` at vtable slots 0..2: d3d calls
`AddRef`/`Release` through the guest vtable when it takes or drops a
reference, and `sab_surface_from_guest` must keep returning the surface
while a reference is held.

## 3. Color-keyed textures

The shader discards a stage-0 texel when `D3DRS_COLORKEYENABLE` is on and
either:

* the uploaded RGBA texel has alpha 0 (ddraw marking keyed texels), or
* its RGB is within 2/255 of `surface->color_key` (converted from
  `surface->format`).

So ddraw only needs to fill `has_color_key`/`color_key` in `struct
sab_surface` from `IDirectDrawSurface7::SetColorKey`; either alpha-zero
marking or leaving the RGB untouched works.

## 4. `sab_surface_upload` when `sync == SAB_SYNC_BOTH`

A freshly created surface may have `gl_tex == 0` while `sync` is already
`SAB_SYNC_BOTH` (nothing is newer than anything). d3d handles this by
calling `sab_surface_upload` whenever `gl_tex == 0`, and ddraw should then
create the texture and set `sync = BOTH`. If ddraw prefers to create
textures eagerly, that is fine too.

## 5. GL context lifetime and state

d3d caches GL programs, VBOs and a white texture and assumes ddraw keeps one
GL 3.3 core context current for the lifetime of every device. Do not destroy
or recreate the context while a device exists. d3d leaves GL state
(program, VAO, texture units, blend/depth/stencil, viewport) configured
after a draw; ddraw's presentation path should set whatever state it needs.

## 6. Render-target formats

CreateDevice accepts any non-depth surface. ddraw must provide GL color
attachments for `SAB_FMT_RGB565`, `XRGB1555`, `ARGB1555`, `ARGB4444`,
`XRGB8888` and `ARGB8888` and a depth/stencil attachment for `Z16` and
`Z24S8`. We also enumerate an 8-bit paletted texture format
(`DDPF_PALETTEINDEXED8`); ddraw must apply the surface's palette when
uploading `SAB_FMT_PAL8` textures. If palette uploads are not implemented
yet, remove that enumeration entry from `enum_texture_formats` until they
are.

## 7. Optional: shared device/context notification

If ddraw ever needs to evict GL objects (context loss, device reset), a
`void sab_d3d_invalidate_gl(void)` callback would let us drop the program
cache. Not needed for the first integration; we do not call it.
