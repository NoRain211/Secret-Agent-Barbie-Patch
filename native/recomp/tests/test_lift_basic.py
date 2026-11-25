"""Instruction-lift tests for the integer core.

Each test assembles a tiny i386 routine, lifts it, compiles the generated C
against the real helper header and a stub runtime, and checks registers,
memory and EFLAGS after execution.
"""

from __future__ import annotations

import pytest

from native.recomp.tests.harness import run_layout, run_snippet

FLAGS = "(eax & 0x8D5u)"


def _run(tmp_path, asm, checks, setup=""):
    result = run_snippet(asm, tmp_path, setup=setup, checks=checks)
    assert result.ok, result.stderr
    assert "unimplemented=0" in result.stderr
    return result


def test_mov_add_and_flags(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x7FFFFFFF
    add eax, 1
    pushfd
    pop edx
    ret
""",
        """
CHECK(eax == 0x80000000u);
CHECK((edx & 0x8D5u) == 0x894u); /* OF|SF|PF|AF, no CF/ZF */
""",
    )


def test_sub_cmp_signed_and_unsigned(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 5
    cmp eax, 7
    pushfd
    pop ebx
    mov ecx, -1
    cmp ecx, 1
    pushfd
    pop edx
    ret
""",
        """
CHECK((ebx & 0x8D5u) == 0x91u);   /* CF|SF|AF */
CHECK((edx & 0x8D5u) == 0x80u);   /* SF, no CF: signed -1 < 1 */
""",
    )


def test_adc_sbb_and_inc_dec_preserve_cf(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    stc
    mov eax, 1
    adc eax, 1
    pushfd
    pop ebx
    stc
    mov ecx, 5
    sbb ecx, 2
    pushfd
    pop edx
    mov esi, 0
    stc
    inc esi
    pushfd
    pop edi
    ret
""",
        """
CHECK(eax == 3);
CHECK((ebx & 0x8D5u) == 0x04u);   /* PF, CF cleared by the carry out */
CHECK(ecx == 2);
CHECK((edx & 0x8D5u) == 0u);     /* 5 - 2 - 1 = 2: no arithmetic flags */
CHECK(esi == 1);
CHECK((edi & 0x1u) == 1u);        /* INC leaves CF alone */
""",
    )


def test_inc_dec_auxiliary_carry(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x0F
    inc eax
    pushfd
    pop ebx
    mov ecx, 0x10
    dec ecx
    pushfd
    pop edx
    ret
""",
        """
CHECK(eax == 0x10);
CHECK((ebx & 0x10u) == 0x10u); /* 0x0F + 1 carries out of bit 3 */
CHECK(ecx == 0x0F);
CHECK((edx & 0x10u) == 0x10u); /* 0x10 - 1 borrows from bit 4 */
""",
    )


def test_logical_and_test_flags(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0xF0F0F0F0
    and eax, 0
    pushfd
    pop ebx
    mov ecx, 0xF0
    test ecx, 0x0F
    pushfd
    pop edx
    ret
""",
        """
CHECK(eax == 0);
CHECK((ebx & 0x8D5u) == 0x44u);   /* ZF|PF, CF/OF cleared */
CHECK((edx & 0x8D5u) == 0x44u);
""",
    )


def test_shifts_and_rotates(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x80000001
    shl eax, 1
    pushfd
    pop ebx
    mov ecx, 0x80000000
    sar ecx, 1
    pushfd
    pop edx
    mov esi, 1
    ror esi, 1
    pushfd
    pop edi
    ret
""",
        """
CHECK(eax == 2);
CHECK((ebx & 0x8D5u) == 0x801u);  /* CF|OF */
CHECK(ecx == 0xC0000000u);
CHECK((edx & 0x8D5u) == 0x84u);   /* SF|PF */
CHECK(esi == 0x80000000u);
CHECK((edi & 0x8D5u) == 0x885u);  /* CF|OF|SF|PF */
""",
    )


def test_shld_shrd_and_variable_count(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x12345678
    mov ebx, 0x9ABCDEF0
    shld eax, ebx, 4
    mov ecx, 8
    shr ebx, cl
    mov edx, 0x80000000
    sar edx, cl
    ret
""",
        """
CHECK(eax == 0x23456789u);
CHECK(ebx == 0x009ABCDEu);
CHECK(edx == 0xFF800000u);
""",
    )


def test_imul_mul_div_idiv(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x10000
    imul eax, eax
    pushfd
    pop ebx
    mov ecx, 7
    mov eax, 100
    xor edx, edx
    div ecx
    mov esi, eax
    mov edi, edx
    mov ecx, 7
    mov eax, -100
    mov edx, -1
    idiv ecx
    ret
""",
        """
CHECK(eax == 0xFFFFFFF2u); /* -14 */
CHECK(edx == 0xFFFFFFFEu); /* -2 */
CHECK((ebx & 0x801u) == 0x801u); /* CF|OF from the overflowing IMUL */
CHECK(esi == 14);
CHECK(edi == 2);
""",
    )


def test_one_operand_and_three_operand_imul(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x1000
    mov ecx, 0x10
    imul ecx
    mov esi, eax
    mov edi, edx
    mov eax, 3
    imul ebx, eax, 7
    mov eax, -5
    imul ebx, eax, -3
    ret
""",
        """
CHECK(esi == 0x10000);
CHECK(edi == 0); /* 0x1000 * 0x10 = 0x10000 => EDX:EAX = 0:0x10000 */
CHECK(ebx == 15);
""",
    )


def test_movzx_movsx_lea_xchg(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov byte ptr [0x57A000], 0x80
    movzx eax, byte ptr [0x57A000]
    movsx ebx, byte ptr [0x57A000]
    mov word ptr [0x57A010], 0xFFFF
    movzx ecx, word ptr [0x57A010]
    lea edx, [esi + esi*4 + 8]
    mov esi, 0x11111111
    mov edi, 0x22222222
    xchg esi, edi
    ret
""",
        """
CHECK(eax == 0x80);
CHECK(ebx == 0xFFFFFF80u);
CHECK(ecx == 0xFFFF);
CHECK(edx == 8);
CHECK(esi == 0x22222222u);
CHECK(edi == 0x11111111u);
""",
        setup="g_esi = 0;",
    )


def test_push_pop_and_pushad(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x11111111
    mov ebx, 0x22222222
    mov ecx, 0x33333333
    mov edx, 0x44444444
    push eax
    push ebx
    pop ecx
    pop edx
    pushad
    popad
    ret
""",
        """
CHECK(ecx == 0x22222222u);
CHECK(edx == 0x11111111u);
CHECK(eax == 0x11111111u);
CHECK(ebx == 0x22222222u);
CHECK(ecx == 0x22222222u);
CHECK(edx == 0x11111111u);
CHECK(esp == 0x017FFFF4u);
""",
        setup="",
    )


def test_push_imm_sign_extension(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    push -1
    pop eax
    push 0x7F
    pop ebx
    push 0x12345678
    pop ecx
    ret
""",
        """
CHECK(eax == 0xFFFFFFFFu);
CHECK(ebx == 0x7F);
CHECK(ecx == 0x12345678u);
""",
    )


def test_fs_segment_relative_memory(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, dword ptr fs:[0x2C]
    mov dword ptr fs:[0x100], eax
    mov ecx, dword ptr fs:[0]
    mov dword ptr fs:[0x104], ecx
    ret
""",
        """
CHECK(eax == 0x12345678u);
CHECK(ecx == 0xAABBCCDDu);
CHECK(MEM32(0x10000 + 0x100) == 0x12345678u);
CHECK(MEM32(0x10000 + 0x104) == 0xAABBCCDDu);
""",
        setup="""
sab_wr32(0x10000 + 0x2C, 0x12345678u);
sab_wr32(0x10000 + 0x000, 0xAABBCCDDu);
""",
    )


def test_setcc_cmovcc(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    xor eax, eax
    mov ebx, 5
    cmp ebx, 5
    sete al
    mov ecx, 1
    mov edx, 2
    cmove ecx, edx
    xor esi, esi
    cmp ebx, 4
    setg al
    movzx esi, al
    ret
""",
        """
CHECK(eax == 1);
CHECK(ecx == 2);
CHECK(esi == 1);
""",
    )


def test_bit_ops_and_bswap(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov eax, 0x80000000
    bt eax, 31
    pushfd
    pop ebx
    bts eax, 0
    mov ecx, 0x100
    bsf edx, ecx
    bsr esi, ecx
    mov edi, 0x11223344
    bswap edi
    ret
""",
        """
CHECK(eax == 0x80000001u);
CHECK((ebx & 1u) == 1u);
CHECK(edx == 8);
CHECK(esi == 8);
CHECK(edi == 0x44332211u);
""",
    )


def test_loop_and_jecxz(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    xor eax, eax
    mov ecx, 3
L1:
    inc eax
    loop L1
    xor ebx, ebx
    xor ecx, ecx
    jecxz L2
    mov ebx, 99
L2:
    ret
""",
        """
CHECK(eax == 3);
CHECK(ecx == 0);
CHECK(ebx == 0);
""",
    )


def test_memory_widths_and_conditional_branch(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov dword ptr [0x57A000], 0x12345678
    mov eax, dword ptr [0x57A000]
    mov word ptr [0x57A004], 0xBEEF
    movzx ecx, word ptr [0x57A004]
    mov byte ptr [0x57A008], 0xFF
    movsx edx, byte ptr [0x57A008]
    cmp eax, 0x12345678
    jne wrong
    mov esi, 1
    jmp done
wrong:
    mov esi, 2
done:
    ret
""",
        """
CHECK(esi == 1);
CHECK(ecx == 0xBEEF);
CHECK(edx == 0xFFFFFFFFu);
CHECK(MEM32(0x57A000) == 0x12345678u);
""",
    )


def test_string_instructions(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov dword ptr [0x57A000], 0x11223344
    mov dword ptr [0x57A004], 0x55667788
    mov esi, 0x57A000
    mov edi, 0x57B000
    mov ecx, 2
    rep movsd
    mov edi, 0x57C000
    mov eax, 0x11223344
    mov ecx, 2
    rep stosd
    mov esi, 0x57C000
    mov edi, 0x57C000
    mov ecx, 2
    repe cmpsd
    pushfd
    pop ebx
    mov edi, 0x57D008
    mov byte ptr [0x57D001], 0x44
    mov al, 0x44
    mov ecx, 8
    std
    repne scasb
    cld
    ret
""",
        """
CHECK(MEM32(0x57B000) == 0x11223344u);
CHECK(MEM32(0x57B004) == 0x55667788u);
CHECK(MEM32(0x57C000) == 0x11223344u);
CHECK(MEM32(0x57C004) == 0x11223344u);
CHECK((ebx & 0x44u) == 0x44u);         /* cmpsd of equal dwords */
CHECK(edi == 0x57D000u);               /* backward scan found 0x44 at D001 */
CHECK(ecx == 0);
""",
    )


def test_rep_ne_scasb_and_direction_flag(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    mov edi, 0x57A000
    mov byte ptr [0x57A000], 'a'
    mov byte ptr [0x57A001], 'b'
    mov byte ptr [0x57A002], 'c'
    mov al, 'b'
    mov ecx, 3
    repne scasb
    pushfd
    pop ebx
    ret
""",
        """
CHECK(ecx == 1);
CHECK(edi == 0x57A002u);
CHECK((ebx & 0x40u) == 0x40u); /* ZF set: the compare matched */
""",
    )


def test_direct_call_stdcall_ret_n(tmp_path):
    result = run_layout(
        """
.globl entry
entry:
    push 2
    push 3
    call callee
    mov ebx, eax
    ret
.org 0x100
.globl callee
callee:
    mov eax, dword ptr [esp + 4]
    add eax, dword ptr [esp + 8]
    ret 8
""",
        tmp_path,
        offsets=[0, 0x100],
        checks="""
CHECK(ebx == 5);
CHECK(esp == 0x017FFFF4u);
""",
    )
    assert result.ok, result.stderr


def test_direct_call_cdecl(tmp_path):
    result = run_layout(
        """
.globl entry
entry:
    push 7
    push 9
    call callee
    add esp, 8
    mov ebx, eax
    ret
.org 0x100
.globl callee
callee:
    mov eax, dword ptr [esp + 4]
    sub eax, dword ptr [esp + 8]
    ret
""",
        tmp_path,
        offsets=[0, 0x100],
        checks="""
CHECK(ebx == 2);
CHECK(esp == 0x017FFFF4u);
""",
    )
    assert result.ok, result.stderr


def test_indirect_call_through_register(tmp_path):
    result = run_layout(
        """
.globl entry
entry:
    mov eax, 0x401100
    push 41
    call eax
    add esp, 4
    mov ebx, eax
    ret
.org 0x100
.globl callee
callee:
    mov eax, dword ptr [esp + 4]
    add eax, 1
    ret
""",
        tmp_path,
        offsets=[0, 0x100],
        setup="g_test_icall = test_icall;",
        extra_c="""
static void test_icall(uint32_t va) {
    if (va == 0x401100u) sub_00401100();
    else { fprintf(stderr, "bad target %08X\\n", va); exit(4); }
}
""",
        checks="""
CHECK(ebx == 42);
""",
    )
    assert result.ok, result.stderr


def test_tail_jump_to_generated_function(tmp_path):
    result = run_layout(
        """
.globl entry
entry:
    mov eax, 7
    jmp tail
.org 0x100
.globl tail
tail:
    add eax, 1
    ret
""",
        tmp_path,
        offsets=[0, 0x100],
        checks="""
CHECK(eax == 8);
CHECK(esp == 0x017FFFF4u);
""",
    )
    assert result.ok, result.stderr


def test_conditional_branch_falls_into_next_function(tmp_path):
    # The not-taken path of the last jz runs into `tailfn`, a separate
    # generated function; it must run (MSVC printf's loop/epilogue shape).
    result = run_layout(
        """
.globl entry
entry:
    mov eax, 1
    jmp check
done0:
    ret
check:
    test eax, eax
    jz done0
.org 0x10
.globl tailfn
tailfn:
    add eax, 41
    ret
""",
        tmp_path,
        offsets=[0, 0x10],
        checks="""
CHECK(eax == 42);
CHECK(esp == 0x017FFFF4u);
""",
    )
    assert result.ok, result.stderr
    assert "unimplemented=0" in result.stderr


def test_straight_line_code_falls_into_next_function(tmp_path):
    result = run_layout(
        """
.globl entry
entry:
    mov eax, 2
.org 0x10, 0x90
.globl tailfn
tailfn:
    add eax, 41
    ret
""",
        tmp_path,
        offsets=[0, 0x10],
        checks="""
CHECK(eax == 43);
CHECK(esp == 0x017FFFF4u);
""",
    )
    assert result.ok, result.stderr
    assert "unimplemented=0" in result.stderr


def test_msvc_memmove_is_replaced_by_host_implementation(tmp_path):
    # A function starting with VC6 memcpy/memmove's exact entry bytes is not
    # translated; it runs the host memmove (cdecl dst, src, count -> dst).
    result = run_layout(
        """
.globl entry
entry:
    sub esp, 16
    mov dword ptr [esp+8], 0x11223344
    lea eax, [esp+8]
    lea edx, [esp+12]
    push 4
    push eax
    push edx
    call memmv
    add esp, 12
    lea edx, [esp+12]
    sub eax, edx
    mov ecx, [esp+12]
    add esp, 16
    ret
.org 0x40, 0x90
.globl memmv
memmv:
    .byte 0x55, 0x8b, 0xec, 0x57, 0x56, 0x8b, 0x75, 0x0c, 0x8b, 0x4d, 0x10, 0x8b, 0x7d, 0x08
    int3
""",
        tmp_path,
        offsets=[0, 0x40],
        checks="""
CHECK(ecx == 0x11223344u);
CHECK(eax == 0);
CHECK(esp == 0x017FFFF4u);
""",
    )
    assert result.ok, result.stderr
    assert "unimplemented=0" in result.stderr
