"""PE32 front-end tests.

The input PE is built at test time with i686-w64-mingw32-gcc.  It is not
committed and contains no game data.
"""

from __future__ import annotations

import subprocess

import pytest

from native.recomp.pe import PEImage, PEError


@pytest.fixture(scope="module")
def tiny_exe(tmp_path_factory) -> str:
    directory = tmp_path_factory.mktemp("tiny-pe")
    source = directory / "tiny.c"
    exe = directory / "tiny.exe"
    source.write_text(
        """
#include <windows.h>
static int counter;
static int bump(int x) { counter += x; return counter; }
static void *const table[] = { (void*)bump, (void*)bump };
int main(void) { return bump(1) + (table[0] != 0); }
""",
        encoding="utf-8",
    )
    subprocess.run(
        [
            "i686-w64-mingw32-gcc",
            "-O0",
            "-o",
            str(exe),
            str(source),
            "-Wl,--dynamicbase",
            "-Wl,--image-base,0x400000",
        ],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    return str(exe)


def test_headers_and_sections(tiny_exe):
    image = PEImage(tiny_exe)
    assert image.file_image_base == 0x400000
    assert image.base == 0x400000
    assert image.text.name == ".text"
    assert image.text_start == 0x401000
    assert image.text.virtual_size > 0
    assert image.text_end > image.text_start
    assert image.entry_va == 0x400000 + image.va_to_rva(image.entry_va)
    assert image.contains(image.entry_va, 4)
    assert any(section.name == ".reloc" for section in image.sections)
    assert len(image.sections) >= 3


def test_read_and_zero_fill(tiny_exe):
    image = PEImage(tiny_exe)
    entry = image.read(image.entry_va, 8)
    assert len(entry) == 8
    assert image.read_u32(image.text_start) == int.from_bytes(
        image.text._raw[:4], "little"
    )
    # Reading the uninitialised tail of a section is valid and reads zeros.
    ragged = next(
        (
            section
            for section in image.sections
            if section.virtual_size > section.raw_size > 0
        ),
        None,
    )
    if ragged is not None:
        tail = image.read(ragged.va + ragged.raw_size, min(4, ragged.virtual_size - ragged.raw_size))
        assert tail == b"\x00" * len(tail)
    with pytest.raises(PEError):
        image.read(0xFFFFFFFF, 4)


def test_imports_have_iat_slots(tiny_exe):
    image = PEImage(tiny_exe)
    assert image.imports
    dlls = {imp.dll for imp in image.imports}
    assert any("KERNEL32" in dll for dll in dlls)
    for imp in image.imports:
        assert image.contains(imp.iat_va, 4)
        assert imp.name is not None or imp.ordinal
    slots = image.iat_slots()
    assert len(slots) == len(image.imports)


def test_relocations_and_code_pointers(tiny_exe):
    image = PEImage(tiny_exe)
    assert image.relocations
    assert all(image.contains(reloc.location_va, 4) for reloc in image.relocations)
    code_pointers = list(image.code_pointer_relocations())
    assert code_pointers
    for reloc in code_pointers:
        assert image.is_text(reloc.value)
        assert image.contains(reloc.location_va, 4)


def test_rejects_non_pe(tmp_path):
    bogus = tmp_path / "bogus.bin"
    bogus.write_bytes(b"not a PE file")
    with pytest.raises(PEError):
        PEImage(str(bogus))
