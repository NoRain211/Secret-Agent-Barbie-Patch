"""PE32 front end for the static recompiler.

The player's ``SecretAgent.exe`` is a 32-bit MSVC executable.  This module
parses the bits the recompiler needs and normalises every address to the
guest's load address (``0x00400000``):

* headers, sections and the entry point,
* the import table (IAT slot VA for every ``dll!name`` / ordinal),
* base relocations (which make every absolute code pointer discoverable),
* a VA -> bytes reader that zero-fills the uninitialised tail of a section.

``pefile`` does the structural parsing.  Everything is exposed in terms of
guest VAs, never RVAs, because both the lifter and the generated C work with
the guest's view of the image.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable, Optional

import pefile

#: The guest memory map reserves the image at this base (native/DESIGN.md).
GUEST_IMAGE_BASE = 0x00400000

#: IMAGE_FILE_MACHINE_I386
_MACHINE_I386 = 0x014C
#: IMAGE_FILE_RELOCS_STRIPPED
_FILE_RELOCS_STRIPPED = 0x0001
#: IMAGE_REL_BASED_HIGHLOW
_REL_BASED_HIGHLOW = 3


class PEError(Exception):
    """The input is not a PE32 image we can recompile."""


@dataclass(frozen=True)
class Section:
    name: str
    va: int
    virtual_size: int
    raw_size: int
    characteristics: int
    _raw: bytes

    @property
    def end_va(self) -> int:
        return self.va + self.virtual_size

    @property
    def is_code(self) -> bool:
        # IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE
        return bool(self.characteristics & 0x00000020) or bool(
            self.characteristics & 0x20000000
        )


@dataclass(frozen=True)
class Import:
    dll: str
    name: Optional[str]
    ordinal: int
    iat_va: int


@dataclass(frozen=True)
class Relocation:
    """A HIGHLOW base relocation.

    ``location_va`` is the address of the dword to fix up; ``value`` is the
    dword currently stored there (already normalised to the guest base).
    """

    location_va: int
    value: int


class PEImage:
    """A parsed PE32 image addressed by guest VAs."""

    def __init__(self, path: str):
        self.path = path
        try:
            pe = pefile.PE(path, fast_load=True)
            pe.parse_data_directories(
                directories=[
                    pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
                    pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_BASERELOC"],
                    pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IAT"],
                ]
            )
        except pefile.PEFormatError as exc:  # pragma: no cover - error path
            raise PEError(f"{path}: not a PE file: {exc}") from exc
        self._pe = pe
        header = pe.FILE_HEADER
        optional = pe.OPTIONAL_HEADER

        if header.Machine != _MACHINE_I386:
            raise PEError(
                f"{path}: machine 0x{header.Machine:04X} is not i386 (0x014C)"
            )
        if optional.Magic != 0x10B:
            raise PEError(
                f"{path}: optional-header magic 0x{optional.Magic:04X} is not PE32"
            )
        if header.Characteristics & _FILE_RELOCS_STRIPPED:
            raise PEError(f"{path}: relocations are stripped; cannot discover code pointers")

        self.file_image_base = int(optional.ImageBase)
        # The runtime always maps the image at GUEST_IMAGE_BASE.  Rebase every
        # address from the file's preferred base if they differ.
        self.base = GUEST_IMAGE_BASE
        self.entry_va = self._va(int(optional.AddressOfEntryPoint))
        self.size_of_image = int(optional.SizeOfImage)
        self.size_of_headers = int(optional.SizeOfHeaders)
        self.characteristics = int(header.Characteristics)

        self.sections: list[Section] = []
        for section in pe.sections:
            name = section.Name.rstrip(b"\x00").decode("latin-1")
            self.sections.append(
                Section(
                    name=name,
                    va=self._va(int(section.VirtualAddress)),
                    virtual_size=int(section.Misc_VirtualSize),
                    raw_size=int(section.SizeOfRawData),
                    characteristics=int(section.Characteristics),
                    _raw=section.get_data(),
                )
            )
        if not self.sections:
            raise PEError(f"{path}: no sections")

        self.text = self._find_text_section()
        if not self.text.is_code:
            raise PEError(f"{path}: .text is not marked executable")
        if not self.contains(self.entry_va):
            raise PEError(
                f"{path}: entry point 0x{self.entry_va:08X} is outside every section"
            )

        self.imports = self._parse_imports()
        self.relocations = self._parse_relocations()

    # ── address helpers ────────────────────────────────────────────────
    def _va(self, rva: int) -> int:
        return self.base + rva

    def va_to_rva(self, va: int) -> int:
        return (va - self.base) & 0xFFFFFFFF

    def section_for(self, va: int) -> Optional[Section]:
        for section in self.sections:
            if section.va <= va < section.end_va:
                return section
        return None

    def contains(self, va: int, size: int = 1) -> bool:
        return self.section_for(va) is not None and self.section_for(
            va + size - 1
        ) is not None

    def is_text(self, va: int) -> bool:
        return self.text.va <= va < self.text.end_va

    @property
    def text_start(self) -> int:
        return self.text.va

    @property
    def text_end(self) -> int:
        return self.text.end_va

    # ── byte access ─────────────────────────────────────────────────────
    def read(self, va: int, size: int, *, zero_fill: bool = True) -> bytes:
        """Read ``size`` bytes at ``va``.

        The uninitialised tail of a section reads as zero (that is what the
        loader maps).  A read that leaves the image raises ``PEError`` unless
        ``zero_fill`` is false, in which case a short/empty result is returned.
        """
        if size < 0:
            raise ValueError("negative read size")
        if size == 0:
            return b""
        out = bytearray()
        pos = va
        remaining = size
        while remaining:
            section = self.section_for(pos)
            if section is None:
                if zero_fill:
                    raise PEError(
                        f"read of {size} bytes at 0x{va:08X} leaves the image"
                    )
                break
            offset_in_section = pos - section.va
            available = min(remaining, section.virtual_size - offset_in_section)
            raw_available = max(
                0, min(available, section.raw_size - offset_in_section)
            )
            if raw_available:
                start = offset_in_section
                out += section._raw[start : start + raw_available]
            if raw_available < available:
                out += b"\x00" * (available - raw_available)
            pos += available
            remaining -= available
        return bytes(out)

    def read_u8(self, va: int) -> int:
        return self.read(va, 1)[0]

    def read_u16(self, va: int) -> int:
        return int.from_bytes(self.read(va, 2), "little")

    def read_u32(self, va: int) -> int:
        return int.from_bytes(self.read(va, 4), "little")

    def read_u64(self, va: int) -> int:
        return int.from_bytes(self.read(va, 8), "little")

    # ── tables ──────────────────────────────────────────────────────────
    def _find_text_section(self) -> Section:
        for section in self.sections:
            if section.name == ".text":
                return section
        for section in self.sections:
            if section.is_code:
                return section
        raise PEError(f"{self.path}: no executable section")

    def _parse_imports(self) -> list[Import]:
        imports: list[Import] = []
        for entry in getattr(self._pe, "DIRECTORY_ENTRY_IMPORT", []) or []:
            dll = entry.dll.decode("latin-1").upper()
            if not dll.endswith(".DLL") and "." not in dll:
                dll += ".DLL"
            for imp in entry.imports:
                # pefile's ImportData.address is a VA relative to ImageBase.
                rva = int(imp.address) - self.file_image_base
                iat_va = self._va(rva & 0xFFFFFFFF)
                name = imp.name.decode("latin-1") if imp.name else None
                imports.append(
                    Import(
                        dll=dll,
                        name=name,
                        ordinal=int(imp.ordinal or 0),
                        iat_va=iat_va,
                    )
                )
        return imports

    def _parse_relocations(self) -> list[Relocation]:
        relocations: list[Relocation] = []
        for block in getattr(self._pe, "DIRECTORY_ENTRY_BASERELOC", []) or []:
            for entry in block.entries:
                if entry.type != _REL_BASED_HIGHLOW:
                    continue
                location_va = self._va(int(entry.rva))
                try:
                    value = self.read_u32(location_va)
                except PEError:
                    continue
                # Values in the file are based at the file's preferred base.
                if self.file_image_base != self.base:
                    value = (value - self.file_image_base + self.base) & 0xFFFFFFFF
                relocations.append(Relocation(location_va, value))
        return relocations

    # ── convenience queries used by analysis ────────────────────────────
    def code_pointer_relocations(self) -> Iterable[Relocation]:
        """Relocations whose stored value points into ``.text``."""
        return (
            reloc
            for reloc in self.relocations
            if self.is_text(reloc.value)
        )

    def iat_slots(self) -> set[int]:
        return {imp.iat_va for imp in self.imports}

    def describe(self) -> str:
        lines = [
            f"PE32 {self.path}",
            f"  image base 0x{self.file_image_base:08X}"
            + (f" (rebased to 0x{self.base:08X})" if self.file_image_base != self.base else ""),
            f"  entry 0x{self.entry_va:08X}",
            f"  sections:",
        ]
        for section in self.sections:
            lines.append(
                f"    {section.name:<8} VA 0x{section.va:08X} "
                f"vsize 0x{section.virtual_size:X} raw 0x{section.raw_size:X}"
            )
        dlls = sorted({imp.dll for imp in self.imports})
        lines.append(f"  imports: {len(self.imports)} functions from {len(dlls)} DLLs")
        lines.append(f"  relocations: {len(self.relocations)} HIGHLOW")
        return "\n".join(lines)
