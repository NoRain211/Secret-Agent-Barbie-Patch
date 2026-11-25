# Third-Party Notices

The native widescreen patch signatures, aspect-ratio adjustments, and FOV
behavior are based on
[AlphaYellowWidescreenFixes](https://github.com/alphayellow1/AlphaYellowWidescreenFixes),
copyright (c) 2024 AlphaYellow, used under the MIT License:

> MIT License
>
> Copyright (c) 2024 AlphaYellow
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

The gamepad bridge loads [SDL3](https://github.com/libsdl-org/SDL), shipped as
the unmodified `SDL3.dll` from SDL 3.4.18, under the zlib License:

> Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>
>
> This software is provided 'as-is', without any express or implied
> warranty.  In no event will the authors be held liable for any damages
> arising from the use of this software.
>
> Permission is granted to anyone to use this software for any purpose,
> including commercial applications, and to alter it and redistribute it
> freely, subject to the following restrictions:
>
> 1. The origin of this software must not be misrepresented; you must not
>    claim that you wrote the original software. If you use this software
>    in a product, an acknowledgment in the product documentation would be
>    appreciated but is not required.
> 2. Altered source versions must be plainly marked as such, and must not be
>    misrepresented as being the original software.
> 3. This notice may not be removed or altered from any source distribution.

The native Linux runtime (`native/`) uses the following:

- [SDL 3.4.18](https://github.com/libsdl-org/SDL), downloaded at build time,
  under the zlib License.
- [stb_truetype](https://github.com/nothings/stb) 1.26, as modified by
  [Dear ImGui](https://github.com/ocornut/imgui), copyright (c) 2017 Sean
  Barrett, in `native/runtime/user32/stb_truetype.h`, used under the MIT
  License (the file also offers a public-domain dedication). The full license
  text is at the end of that file. No font files are distributed; system fonts
  are loaded at runtime.
- [xboxrecomp](https://github.com/NoRain211/xboxrecomp), copyright (c) 2026
  sp00nz, used under the MIT License: `native/recomp/disasm.py` is vendored
  from it, and the recompiler's register, flag and x87 model is adapted from
  its design (credited in the source files).
