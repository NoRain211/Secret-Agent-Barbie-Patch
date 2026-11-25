"""x87 lift tests.

The game is float-heavy.  These tests check stack discipline, memory
rounding, the comparison/status-word idiom and the transcendental mappings.
Values are compared with a tolerance where libm is involved; integer stores
and control-word effects are exact.
"""

from __future__ import annotations

import math

from native.recomp.tests.harness import run_layout, run_snippet


def _run(tmp_path, asm, checks, setup=""):
    result = run_snippet(asm, tmp_path, setup=setup, checks=checks)
    assert result.ok, result.stderr
    assert "unimplemented=0" in result.stderr
    return result


def test_fld_fadd_fstp(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fadd dword ptr [0x57A004]
    fstp dword ptr [0x57A010]
    ret
""",
        """
CHECK(sab_rc_fp_top == 0);
CHECK(fabsf(MEMF(0x57A010) - 4.25f) < 1e-6f);
""",
        setup="sab_rc_wr_f32(0x57A000, 1.5f); sab_rc_wr_f32(0x57A004, 2.75f);",
    )


def test_fmul_fdiv_and_reversed_forms(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fld dword ptr [0x57A004]
    fsubp
    fstp dword ptr [0x57A010]
    fld dword ptr [0x57A000]
    fld dword ptr [0x57A004]
    fsubrp
    fstp dword ptr [0x57A014]
    fld dword ptr [0x57A000]
    fld dword ptr [0x57A004]
    fdivp
    fstp dword ptr [0x57A018]
    fld dword ptr [0x57A000]
    fld dword ptr [0x57A004]
    fdivrp
    fstp dword ptr [0x57A01C]
    fld dword ptr [0x57A000]
    fmul dword ptr [0x57A004]
    fstp dword ptr [0x57A020]
    ret
""",
        """
CHECK(sab_rc_fp_top == 0);
CHECK(fabsf(MEMF(0x57A010) - 3.0f) < 1e-6f);   /* 10 - 7 */
CHECK(fabsf(MEMF(0x57A014) + 3.0f) < 1e-6f);   /* 7 - 10 */
CHECK(fabsf(MEMF(0x57A018) - (10.0f / 7.0f)) < 1e-5f);
CHECK(fabsf(MEMF(0x57A01C) - (7.0f / 10.0f)) < 1e-6f);
CHECK(fabsf(MEMF(0x57A020) - 70.0f) < 1e-5f);
""",
        setup="sab_rc_wr_f32(0x57A000, 10.0f); sab_rc_wr_f32(0x57A004, 7.0f);",
    )


def test_fcom_fnstsw_sahf_less_equal_greater(tmp_path):
    asm = """
.globl test
test:
    fld dword ptr [0x57A000]
    fcomp dword ptr [0x57A004]
    fnstsw ax
    movzx ebx, ax
    sahf
    pushfd
    pop ecx
    ret
"""
    _run(
        tmp_path,
        asm,
        """
CHECK((ecx & 0x8D5u) == 0x001u); /* less: CF */
CHECK((ebx & 0x4700u) == 0x0100u); /* C0 */
CHECK(sab_rc_fp_top == 0);
""",
        setup="sab_rc_wr_f32(0x57A000, 1.0f); sab_rc_wr_f32(0x57A004, 2.0f);",
    )
    _run(
        tmp_path,
        asm,
        """
CHECK((ecx & 0x8D5u) == 0x040u); /* equal: ZF */
CHECK((ebx & 0x4700u) == 0x4000u); /* C3 */
""",
        setup="sab_rc_wr_f32(0x57A000, 2.0f); sab_rc_wr_f32(0x57A004, 2.0f);",
    )
    _run(
        tmp_path,
        asm,
        """
CHECK((ecx & 0x8D5u) == 0x000u); /* greater: no flags */
CHECK((ebx & 0x4700u) == 0x0000u);
""",
        setup="sab_rc_wr_f32(0x57A000, 3.0f); sab_rc_wr_f32(0x57A004, 2.0f);",
    )


def test_fcom_unordered_sets_all_condition_bits(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fcomp dword ptr [0x57A004]
    fnstsw ax
    movzx ebx, ax
    sahf
    pushfd
    pop ecx
    ret
""",
        """
CHECK((ebx & 0x4700u) == 0x4500u); /* C3|C2|C0: unordered */
CHECK((ecx & 0x045u) == 0x045u);   /* CF|ZF|PF from SAHF */
""",
        setup="sab_rc_wr_f32(0x57A000, NAN); sab_rc_wr_f32(0x57A004, 1.0f);",
    )


def test_fild_fistp_rounding_modes(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fistp dword ptr [0x57A010]
    fld dword ptr [0x57A004]
    fistp dword ptr [0x57A014]
    fldcw word ptr [0x57A020]
    fld dword ptr [0x57A030]
    fistp dword ptr [0x57A018]
    ret
""",
        """
CHECK(MEM32(0x57A010) == 0xFFFFFFFEu); /* -2.5 -> -2 (nearest even) */
CHECK(MEM32(0x57A014) == 4);          /* 3.5 -> 4 */
CHECK(MEM32(0x57A018) == 2);          /* 2.9 rounded down */
""",
        setup="""
sab_rc_wr_f32(0x57A000, -2.5f);
sab_rc_wr_f32(0x57A004, 3.5f);
sab_rc_wr_f32(0x57A030, 2.9f);
sab_wr16(0x57A020, 0x067Fu); /* RC=down, PC=double */
""",
    )


def test_fsqrt_fsin_fcos(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fsqrt
    fstp qword ptr [0x57A010]
    fld dword ptr [0x57A004]
    fsin
    fstp qword ptr [0x57A018]
    fld dword ptr [0x57A004]
    fcos
    fstp qword ptr [0x57A020]
    ret
""",
        """
CHECK(fabs(MEMD(0x57A010) - 3.0) < 1e-6);
CHECK(fabs(MEMD(0x57A018) - sin(0.5)) < 1e-9);
CHECK(fabs(MEMD(0x57A020) - cos(0.5)) < 1e-9);
CHECK(sab_rc_fp_top == 0);
""",
        setup="sab_rc_wr_f32(0x57A000, 9.0f); sab_rc_wr_f32(0x57A004, 0.5f);",
    )


def test_fpatan_fyl2x_f2xm1_fscale(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A004]
    fld dword ptr [0x57A000]
    fpatan
    fstp qword ptr [0x57A010]
    fld dword ptr [0x57A008]
    fld dword ptr [0x57A00C]
    fyl2x
    fstp qword ptr [0x57A018]
    fld dword ptr [0x57A020]
    f2xm1
    fstp qword ptr [0x57A040]
    fld dword ptr [0x57A024]
    fld dword ptr [0x57A028]
    fscale
    fstp qword ptr [0x57A030]
    fstp st(0)
    ret
""",
        """
CHECK(fabs(MEMD(0x57A010) - atan2(3.0, 4.0)) < 1e-12);
CHECK(fabs(MEMD(0x57A018) - 8.0) < 1e-12); /* 8 * log2(2) */
CHECK(fabs(MEMD(0x57A040) - (exp2(0.5) - 1.0)) < 1e-12);
CHECK(fabs(MEMD(0x57A030) - 6.0) < 1e-6); /* 0.75 * 2^3 */
CHECK(sab_rc_fp_top == 0);
""",
        setup="""
sab_rc_wr_f32(0x57A000, 4.0f);  /* atan2 x */
sab_rc_wr_f32(0x57A004, 3.0f);  /* atan2 y */
sab_rc_wr_f32(0x57A008, 8.0f);  /* fyl2x st1 */
sab_rc_wr_f32(0x57A00C, 2.0f);  /* fyl2x st0 */
sab_rc_wr_f32(0x57A020, 0.5f);  /* f2xm1 */
sab_rc_wr_f32(0x57A024, 3.0f);  /* fscale exponent */
sab_rc_wr_f32(0x57A028, 0.75f); /* fscale value */
""",
    )


def test_fxch_fchs_fabs_and_constants(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fld dword ptr [0x57A004]
    fxch st(1)
    fsubp
    fstp dword ptr [0x57A010]
    fldpi
    fchs
    fabs
    fstp dword ptr [0x57A014]
    fld1
    fldz
    faddp
    fstp dword ptr [0x57A018]
    ret
""",
        """
CHECK(fabsf(MEMF(0x57A010) + 3.0f) < 1e-6f); /* 4 - 7 after the swap */
CHECK(fabsf(MEMF(0x57A014) - 3.14159265f) < 1e-6f);
CHECK(MEMF(0x57A018) == 1.0f);
CHECK(sab_rc_fp_top == 0);
""",
        setup="sab_rc_wr_f32(0x57A000, 7.0f); sab_rc_wr_f32(0x57A004, 4.0f);",
    )


def test_fcompp_ftst_and_stack_depth(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fld dword ptr [0x57A004]
    fcompp
    fnstsw ax
    movzx ebx, ax
    fld dword ptr [0x57A000]
    ftst
    fnstsw ax
    movzx ecx, ax
    fstp st(0)
    ret
""",
        """
CHECK(sab_rc_fp_top == 0);
CHECK((ebx & 0x4700u) == 0x0000u); /* 2 > 1 */
CHECK((ecx & 0x4700u) == 0x0000u); /* 1 > 0 */
""",
        setup="sab_rc_wr_f32(0x57A000, 1.0f); sab_rc_wr_f32(0x57A004, 2.0f);",
    )


def test_float_return_across_direct_call(tmp_path):
    result = run_layout(
        """
.globl entry
entry:
    call callee
    fstp dword ptr [0x57A010]
    ret
.org 0x100
.globl callee
callee:
    fld dword ptr [0x57A000]
    fmul dword ptr [0x57A004]
    ret
""",
        tmp_path,
        offsets=[0, 0x100],
        setup="sab_rc_wr_f32(0x57A000, 1.25f); sab_rc_wr_f32(0x57A004, 8.0f);",
        checks="""
CHECK(fabsf(MEMF(0x57A010) - 10.0f) < 1e-6f);
CHECK(sab_rc_fp_top == 0);
""",
    )
    assert result.ok, result.stderr


def test_fpu_precision_control_word(tmp_path):
    asm = """
.globl test
test:
    fldcw word ptr [0x57A000]
    fld dword ptr [0x57A004]
    fld dword ptr [0x57A008]
    faddp
    fstp qword ptr [0x57A010]
    ret
"""
    _run(
        tmp_path,
        asm,
        """
CHECK(MEMD(0x57A010) == 16777216.0); /* PC=single: 2^24 + 1 rounds away */
""",
        setup="""
sab_wr16(0x57A000, 0x007Fu); /* PC=24-bit, round nearest */
sab_rc_wr_f32(0x57A004, 16777216.0f);
sab_rc_wr_f32(0x57A008, 1.0f);
""",
    )
    _run(
        tmp_path,
        asm,
        """
CHECK(MEMD(0x57A010) == 16777217.0); /* PC=double keeps the +1 */
""",
        setup="""
sab_wr16(0x57A000, 0x027Fu);
sab_rc_wr_f32(0x57A004, 16777216.0f);
sab_rc_wr_f32(0x57A008, 1.0f);
""",
    )


def test_fnstcw_and_fldcw(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fnstcw word ptr [0x57A000]
    fldcw word ptr [0x57A002]
    fnstcw word ptr [0x57A004]
    ret
""",
        """
CHECK(MEM16(0x57A000) == 0x027Fu);
CHECK(MEM16(0x57A004) == 0x037Fu);
""",
        setup="sab_wr16(0x57A002, 0x037Fu);",
    )


def test_fld80_fst80_roundtrip(tmp_path):
    _run(
        tmp_path,
        """
.globl test
test:
    fld dword ptr [0x57A000]
    fstp tbyte ptr [0x57A010]
    fld tbyte ptr [0x57A010]
    fstp qword ptr [0x57A020]
    ret
""",
        """
CHECK(fabs(MEMD(0x57A020) - 1.5) < 1e-12);
CHECK(sab_rc_fp_top == 0);
""",
        setup="sab_rc_wr_f32(0x57A000, 1.5f);",
    )
