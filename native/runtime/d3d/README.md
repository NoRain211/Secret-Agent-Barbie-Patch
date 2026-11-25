# Direct3D 7 on OpenGL 3.3

This module implements the guest-visible Direct3D 7 COM interfaces
(`IDirect3D7`, `IDirect3DDevice7`, `IDirect3DVertexBuffer7`) on top of the
`gfx.h` surface API owned by `runtime/ddraw`. The game reaches it through
`IDirectDraw7::QueryInterface(IID_IDirect3D7)`, which ddraw answers by
calling our export:

```
SAB_D3D!CreateDirect3D7(ddraw_object_va, out_ptr_va)  // arg_bytes = 8
```

The bridge writes the new `IDirect3D7` guest VA to `out_ptr_va` and returns
`S_OK`. Everything else is standard Direct3D 7: vtable order, stdcall
argument sizes, 32-bit guest structures and guest VAs (never host pointers)
in guest memory.

## Files

| File | Purpose |
| --- | --- |
| `d3d_types.h` | Guest layouts with `_Static_assert`s, D3D7 constants, GUIDs |
| `d3d_math.c` | Row-vector matrix math, projection/XYZRHW clip conversion, attenuation, fog |
| `d3d_fvf.c` | FVF decoding: component order, strides, texcoord sizes |
| `d3d_state.c` | Device state model, D3D7 defaults, D3D→GL enum translation |
| `d3d_shader.c` | Pure GLSL 330 vertex/fragment generation and state hashing |
| `d3d_gl.c` | Program cache, render state, textures, vertex streaming, draws, clear, Load |
| `d3d_device.c` | COM objects, bridges, caps, enumeration, vertex buffers, state blocks |
| `d3d_main.c` | Export registration (`sab_register_d3d`) |
| `tests/` | Unit tests plus a test-only `gfx.h` implementation |

## Rendering model

* D3D matrices are row-major with row vectors. The GL upload deliberately
  passes the row-major array to `glUniformMatrix4fv(..., GL_FALSE, ...)`;
  GL's column-major interpretation is exactly the transpose that
  `(v * M)` needs. Do not transpose the matrices in `d3d_gl.c`.
* Projected clip z is in `[0,w]` in D3D; the vertex shader maps it to
  `[-w,w]` and applies the viewport's min/max z.
* D3D screen coordinates and GL window coordinates are both corner-based;
  the differing rasteriser sample-point conventions cancel, so XYZRHW
  positions map 1:1. A full-screen quad `(0,0)-(w,h)` covers every pixel.
* The GL viewport's Y origin is placed at
  `surface_height - viewport.y - viewport.height`, so D3D's top row lands in
  GL texture row 0 (the top row of ddraw's CPU copy). See
  `CONTRACT_REQUESTS.md`.
* Fixed-function state is compiled into GLSL programs. The shader key
  covers lighting, FVF, texture-stage ops/args/texgen/transforms, fog,
  alpha test, flat shading and user clip planes. Programs are cached by a
  64-bit FNV-1a hash plus a full key comparison (64 entries, cleared on
  overflow).
* Vertex data is decoded from guest memory into a fixed interleaved dynamic
  VBO each draw. D3DCOLOR bytes stay BGRA and the shader swizzles them to
  RGBA. Strided draws and vertex buffers use the same converter.
* Lighting is evaluated in camera space, matching D3D. Up to eight
  directional/point/spot lights, material/vertex sources, attenuation,
  range, spot cones, specular and vertex/table fog are supported.

## Supported surface of D3D7

All `IDirect3D7`, `IDirect3DDevice7` and `IDirect3DVertexBuffer7` vtable
slots exist in the correct order. The substantive methods are:

* EnumDevices (HAL/TnL device with full caps), CreateDevice (HAL/TnL/RGB
  GUIDs), CreateVertexBuffer, EnumZBufferFormats (16/24/24+8),
  EnumTextureFormats, EvictManagedTextures.
* GetCaps, BeginScene/EndScene, render targets, Clear (full/rects,
  target/depth/stencil), all transform states, viewport, material, lights,
  every D3D7 render state, texture-stage states, SetTexture/GetTexture,
  ValidateDevice, SetClipPlane/GetClipPlane, ComputeSphereVisibility,
  GetInfo, Load, PreLoad, state blocks, and every draw entry point.
* Vertex buffer Lock/Unlock (guest memory), ProcessVertices (software
  transform), Optimize, GetVertexBufferDesc.
* Texture-stage operations: all D3DTOP values in the D3D7 header, all
  D3DTA sources and modifiers, TEXCOORDINDEX + camera-space generation,
  texture transforms, address/filter/border state, LOD/anisotropy settings.
* Draw primitives: point list, line list/strip, triangle list/strip/fan;
  interleaved, indexed, strided, indexed strided, vertex-buffer and indexed
  vertex-buffer paths.

## Known approximations / stubs

* `IDirect3DVertexBuffer7::ProcessVerticesStrided` is stubbed with
  `sab_unimplemented` and returns `D3D_OK`. `ProcessVertices` performs the
  transform and copies vertex colours; the optional `D3DVOP_LIGHT` request
  logs `sab_unimplemented` and does not relight vertices.
* Bump-environment mapping (`BUMPENVMAP`, `BUMPENVMAPLUMINANCE`) is
  approximated as a modulate; `PREMODULATE` and the color-oriented ops used
  as alpha ops use documented best-effort formulas.
* Mipmaps are not sampled: `gfx.h` exposes only level-0 pixels, so
  MIPFILTER/LOD bias/MAXMIPLEVEL are ignored (level 0 with point/linear
  filtering).
* `D3DRS_ZBIAS` becomes `glPolygonOffset(0, bias)`; `D3DRS_CLIPPING`,
  `LASTPIXEL`, `COLORKEYBLENDENABLE` and `EDGEANTIALIAS` are accepted but
  have no effect. `D3DZB_USEW` uses normal z (no W buffer).
* Vertex blending uses world matrices 0-3 and no normal blending; B4/B5
  weights beyond four matrices are ignored.
* State blocks snapshot/restore the whole device state (not per-type) and
  do not adjust texture references on apply.
* `ComputeSphereVisibility` uses a conservative clip-space radius and is
  approximate.
* Non-mipmapped textures only; paletted textures rely on ddraw's upload
  conversion.

## Tests

`cmake -S native -B native/build -G Ninja && cmake --build native/build &&
ctest --test-dir native/build --output-on-failure`

Pure tests cover FVF strides/offsets for every position/flag/texcoord
combination, matrix/projection/pre-transformed mapping, light attenuation
and spot/fog math, D3D7 state defaults, enum translation, shader-key hashing
and source generation, and vtable names/order/argument sizes. GL tests
(skip with exit code 77 when no context is available) compile the generated
GLSL for a matrix of FVFs, every texture operation and argument modifier,
fog/alpha/clip variants and eight lights, then draw and read back
pre-transformed, projected, lit, fogged, blended, culled, clipped, stencilled
and depth-tested geometry plus texture cascades and color-keyed textures.
