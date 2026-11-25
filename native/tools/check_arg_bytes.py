#!/usr/bin/env python3
"""Checks every runtime export's stdcall argument size against Windows.

Each game import registered in native/runtime/*/*.c as
{"DLL", "Name", ordinal, fn, arg_bytes} must pop exactly as many stack bytes
as the real function, or the game's stack pointer drifts after every call.
The reference sizes come from the stdcall decoration (_Name@N) in the 32-bit
MinGW-w64 import libraries. Exits 77 (skip) when those libraries are absent.
"""
import pathlib
import re
import subprocess
import sys

NATIVE = pathlib.Path(__file__).resolve().parent.parent
LIBDIR = pathlib.Path("/usr/i686-w64-mingw32/lib")
LIBS = ["kernel32", "user32", "gdi32", "advapi32", "ole32", "winmm", "ddraw", "dsound", "dinput"]
# Not decorated in the import libraries (cdecl, varargs or compiler intrinsics).
KNOWN = {"wsprintfA": 0, "InterlockedIncrement": 4, "InterlockedDecrement": 4,
         "InterlockedExchange": 8}
ENTRY = re.compile(r'\{\s*"([A-Za-z0-9_]+\.DLL)",\s*"([A-Za-z0-9_]+)",\s*\d+,\s*'
                   r'[A-Za-z0-9_]+,\s*([0-9*\s]+?)\s*\}')


def main() -> int:
    if not all((LIBDIR / f"lib{lib}.a").exists() for lib in LIBS):
        print("skip: 32-bit MinGW-w64 import libraries not installed")
        return 77
    real = dict(KNOWN)
    for lib in LIBS:
        out = subprocess.run(["nm", "-g", str(LIBDIR / f"lib{lib}.a")],
                             capture_output=True, text=True, check=True).stdout
        for name, size in re.findall(r"\b_([A-Za-z0-9_]+)@(\d+)\b", out):
            real.setdefault(name, int(size))
    registered = {}
    for path in sorted(NATIVE.glob("runtime/*/*.c")):
        for dll, name, size in ENTRY.findall(path.read_text()):
            registered[name] = (eval(size, {}), path.relative_to(NATIVE))  # "4 * 4"
    imports = [line.split(": ", 1)[1].strip()
               for line in (NATIVE / "imports.txt").read_text().splitlines() if ": " in line]
    failures = 0
    for name in imports:
        if name == "<none>":  # DSOUND ordinal 1 is checked by the dsound tests
            continue
        if name not in registered:
            print(f"FAIL {name}: no runtime export registers it")
            failures += 1
        elif name in real and registered[name][0] != real[name]:
            got, path = registered[name]
            print(f"FAIL {name}: pops {got} bytes, Windows pops {real[name]} ({path})")
            failures += 1
    print(f"checked {len(imports)} imports, {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
