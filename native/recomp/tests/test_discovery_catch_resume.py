"""A C++ catch continuation is a label of its owner, not a function.

MSVC compiles `catch` as a funclet ending `mov eax, <resume>; ret` that is
only listed in an exception table in data. The resume address is loaded as an
immediate, so it used to be taken for a function and the CRT's jump to it
failed (seen in SecretAgent.exe at 0x403543 and 0x40355C).
"""

from __future__ import annotations

import subprocess

from native.recomp.cfg import Analysis
from native.recomp.pe import PEImage

CATCH_ASM = r"""
.intel_syntax noprefix
.text
.globl _entry
_entry:
    call owner
    ret
.org 0x20
owner:
    mov eax, 1
    ret
.org 0x30
funclet:
    mov eax, offset resume
    ret
.org 0x38
resume:
    mov eax, 7
    ret
.data
table:
    .long funclet
"""

POINTER_ASM = r"""
.intel_syntax noprefix
.text
.globl _entry
_entry:
    call get_callback
    call eax
    ret
.org 0x20
get_callback:
    mov eax, offset callback
    ret
.org 0x28
callback:
    mov eax, 5
    ret
.data
table:
    .long get_callback
"""


def analyse(tmp_path, asm_text):
    asm = tmp_path / "t.S"
    exe = tmp_path / "t.exe"
    asm.write_text(asm_text, encoding="utf-8")
    subprocess.run(
        ["i686-w64-mingw32-gcc", "-nostdlib", "-Wl,-e,_entry", "-Wl,--dynamicbase",
         "-Wl,--image-base,0x400000", str(asm), "-o", str(exe)],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    return Analysis(PEImage(str(exe))).run()


def test_catch_continuation_becomes_a_label_of_the_owner(tmp_path):
    functions = analyse(tmp_path, CATCH_ASM)
    assert 0x401038 not in functions            # the resume address is no function
    assert 0x401030 in functions                # the funclet still is
    owner = functions[0x401020]
    assert owner.resume_targets == {0x401038}
    assert 0x401038 in owner.instructions and 0x401038 in owner.leaders


def test_function_returning_a_pointer_is_not_a_catch_funclet(tmp_path):
    functions = analyse(tmp_path, POINTER_ASM)
    # get_callback is called directly, so `mov eax, offset; ret` is an ordinary
    # accessor and its result stays a function.
    assert 0x401028 in functions
    assert not any(cfg.resume_targets for cfg in functions.values())
