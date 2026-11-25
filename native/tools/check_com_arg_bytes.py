#!/usr/bin/env python3
"""Checks every COM method's stdcall argument size against the SDK headers.

Runtime modules register COM methods as {"IFace::Method", fn, arg_bytes}.
arg_bytes must equal the bytes the caller pushed (this + parameters, 8 for
64-bit values), or the guest stack pointer drifts after every call. The
reference signatures come from the MinGW-w64 DirectX and DirectShow headers,
in both their DECLARE_INTERFACE_ (STDMETHOD) and generated C-vtable forms.
Exits 77 (skip) when the headers are absent.
"""
import pathlib
import re
import sys

NATIVE = pathlib.Path(__file__).resolve().parent.parent
INCLUDE = pathlib.Path("/usr/share/mingw-w64/include")
HEADERS = ["ddraw.h", "d3d.h", "dsound.h", "dinput.h", "amstream.h", "mmstream.h",
           "ddstream.h", "austream.h", "unknwn.h"]
WIDE_TYPES = {"STREAM_TIME", "LONGLONG", "ULONGLONG", "REFERENCE_TIME", "LARGE_INTEGER",
              "ULARGE_INTEGER", "double", "DOUBLE"}
REGISTRATION = re.compile(r'\{\s*"([A-Za-z0-9_]+)::([A-Za-z0-9_]+)",\s*[A-Za-z0-9_]+,\s*'
                          r'([0-9*\s]+?)\s*\}')


def param_bytes(params: str) -> int:
    params = re.sub(r"/\*.*?\*/", "", params, flags=re.S).strip()
    if params in ("", "void", "THIS"):
        return 4 if params == "THIS" else 0
    total = 0
    for p in params.split(","):
        p = p.strip()
        if p.startswith("THIS_"):
            total += 4
            p = p[len("THIS_"):].strip()
            if not p:
                continue
        tokens = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", p)
        total += 8 if ("*" not in p and any(t in WIDE_TYPES for t in tokens)) else 4
    return total


def parse_headers() -> dict:
    methods = {}
    for name in HEADERS:
        path = INCLUDE / name
        if not path.exists():
            continue
        text = path.read_text(errors="replace")
        # DECLARE_INTERFACE_(Name, Base) { STDMETHOD(M)(THIS_ ...) PURE; ... };
        for block in re.finditer(r"DECLARE_INTERFACE_?\(\s*(\w+)[^)]*\)\s*\{(.*?)\};", text, re.S):
            iface = block.group(1)
            for m in re.finditer(r"STDMETHOD_?\((?:[^,()]+,\s*)?(\w+)\)\s*\((.*?)\)\s*PURE",
                                 block.group(2), re.S):
                methods.setdefault(iface, {})[m.group(1)] = param_bytes(m.group(2))
        # typedef struct NameVtbl { RET (STDMETHODCALLTYPE *M)(Name *This, ...); } NameVtbl;
        for block in re.finditer(r"typedef struct (\w+)Vtbl\s*\{(.*?)\}\s*\w+Vtbl;", text, re.S):
            iface = block.group(1)
            for m in re.finditer(r"\(STDMETHODCALLTYPE \*(\w+)\)\s*\((.*?)\);", block.group(2), re.S):
                methods.setdefault(iface, {})[m.group(1)] = param_bytes(m.group(2))
    return methods


def main() -> int:
    if not (INCLUDE / "ddraw.h").exists():
        print("skip: MinGW-w64 DirectX headers not installed")
        return 77
    reference = parse_headers()
    failures = checked = unknown = 0
    for path in sorted(NATIVE.glob("runtime/*/*.c")):
        for iface, method, size in REGISTRATION.findall(path.read_text()):
            expected = reference.get(iface, {}).get(method)
            if expected is None:
                unknown += 1
                continue
            checked += 1
            got = eval(size, {})  # "4 * 3"
            if got != expected:
                failures += 1
                print(f"FAIL {iface}::{method}: pops {got} bytes, SDK signature has "
                      f"{expected} ({path.relative_to(NATIVE)})")
    print(f"checked {checked} COM methods, {failures} failures, "
          f"{unknown} without an SDK signature")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
