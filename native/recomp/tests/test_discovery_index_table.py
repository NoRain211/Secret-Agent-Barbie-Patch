"""A switch's byte index table must not become a function.

MSVC two-level switches read `mov al, [reg+index_table]` from .text. The
index table's relocation looks like a code pointer; decoding it as code runs
through alignment padding into the next real function and swallows it (seen
in SecretAgent.exe at 0x493F94, which hid the callback at 0x493FB0).
"""

from __future__ import annotations

import subprocess

import pytest

from native.recomp.cfg import Analysis
from native.recomp.pe import PEImage

ASM = r"""
.intel_syntax noprefix
.text
.globl _entry
_entry:
    push offset callback
    call dispatch2
    add esp, 4
    ret
.org 0x20
dispatch2:
    xor eax, eax
    mov ecx, 2
    mov al, byte ptr [ecx + idx]
    jmp dword ptr [eax*4 + jt2]
.org 0x40
arm0:
    mov eax, 10
    ret
.org 0x46
arm1:
    mov eax, 11
    ret
.org 0x4C
arm2:
    mov eax, 12
    ret
.org 0x54
jt2:
    .long arm0, arm1, arm2
idx:
    .byte 0, 0, 1, 1, 2, 1, 1, 2, 0, 1, 1, 2
.org 0x70, 0x90
callback:
    mov eax, 42
    ret
"""


@pytest.fixture(scope="module")
def functions(tmp_path_factory):
    directory = tmp_path_factory.mktemp("index-table-pe")
    asm = directory / "idx.S"
    exe = directory / "idx.exe"
    asm.write_text(ASM, encoding="utf-8")
    subprocess.run(
        ["i686-w64-mingw32-gcc", "-nostdlib", "-Wl,-e,_entry", "-Wl,--dynamicbase",
         "-Wl,--image-base,0x400000", str(asm), "-o", str(exe)],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    return Analysis(PEImage(str(exe))).run()


def test_index_table_is_not_a_function_and_callback_is(functions):
    starts = set(functions)
    assert 0x401060 not in starts  # idx: data read through [ecx + idx]
    assert 0x401070 in starts      # callback: only referenced by push offset
    assert 0x401070 not in functions[0x401020].instructions


TWO_ARM_ASM = r"""
.intel_syntax noprefix
.text
.globl _entry
_entry:
    call dispatch2
    ret
.org 0x20
dispatch2:
    mov ecx, 3
    xor eax, eax
    mov al, byte ptr [ecx + idx]
    jmp dword ptr [eax*4 + jt2]
.org 0x40
arm0:
    mov eax, 10
    ret
.org 0x46
arm1:
    mov eax, 11
    ret
.org 0x54
jt2:
    .long arm0, arm1
idx:
    .byte 0, 0, 1, 1, 0, 1
"""


def test_two_arm_switch_with_byte_index_table_is_recovered(tmp_path):
    asm = tmp_path / "two.S"
    exe = tmp_path / "two.exe"
    asm.write_text(TWO_ARM_ASM, encoding="utf-8")
    subprocess.run(
        ["i686-w64-mingw32-gcc", "-nostdlib", "-Wl,-e,_entry", "-Wl,--dynamicbase",
         "-Wl,--image-base,0x400000", str(asm), "-o", str(exe)],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    functions = Analysis(PEImage(str(exe))).run()
    body = functions[0x401020].instructions
    assert 0x401040 in body and 0x401046 in body  # both arms stay in the function
    assert 0x401040 not in functions and 0x401046 not in functions
