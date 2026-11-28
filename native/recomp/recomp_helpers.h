/* Support macros and helpers for the statically recompiled Secret Agent
 * Barbie code.  This file is copied into the generated output directory as
 * `recomp_helpers.h`; it is not part of the runtime contract.
 *
 * The register/flag model follows xboxrecomp's documented design (MIT
 * License, Copyright (c) 2026 sp00nz); the x87 precision and integer-rounding
 * helpers are adapted from its templates/runtime/recomp_types.h.  See
 * THIRD_PARTY_NOTICES.md.
 *
 * The conventions come from native/DESIGN.md and native/runtime/include/sab/
 * guest.h: x86 registers are the g_* globals, ebp is a local in each generated
 * function, guest memory is addressed by 32-bit VAs through MEM8/16/32, and
 * calls go through sab_icall unless the target is a generated function.
 *
 * Integer flags are modelled as the architectural EFLAGS bits in a local
 * `uint32_t fl` in every generated function.  That trades the pattern-matched
 * flag inference of xboxrecomp for a simpler, always-correct model: every
 * flag-setting instruction updates `fl`, every reader tests it.
 *
 * x87 state is global because the Win32 ABI returns floats in st(0) and
 * values must survive a call from one generated C function to another.
 */
#ifndef SAB_RECOMP_HELPERS_H
#define SAB_RECOMP_HELPERS_H

#include <fenv.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "sab/guest.h"
#include "sab_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Register aliases (generated code only) ───────────────────────────── */
#define eax g_eax
#define ecx g_ecx
#define edx g_edx
#define ebx g_ebx
#define esi g_esi
#define edi g_edi
#define esp g_esp
/* ebp is a local in every generated function and is deliberately not aliased. */

/* ── Stack ─────────────────────────────────────────────────────────────── */
#define PUSH32(sp, val) sab_push((uint32_t)(val))
#define POP32(sp, dst) ((dst) = sab_pop())

static inline void sab_rc_push16(uint32_t value) {
    g_esp -= 2;
    uint16_t v = (uint16_t)value;
    memcpy(SAB_G2H(g_esp), &v, 2);
}

static inline uint32_t sab_rc_pop16(void) {
    uint16_t v;
    memcpy(&v, SAB_G2H(g_esp), 2);
    g_esp += 2;
    return v;
}

/* x86 push of an 8-bit immediate sign-extends to the operand size. */
/* Host implementation of MSVC 6 memcpy/memmove (cdecl: dst, src, count;
 * returns dst). Pops only the return address, like the original `ret`. */
static inline void sab_rc_host_memmove(void) {
  uint32_t dst = sab_rd32(g_esp + 4u);
  uint32_t src = sab_rd32(g_esp + 8u);
  uint32_t count = sab_rd32(g_esp + 12u);
  if (count != 0) memmove(SAB_G2H(dst), SAB_G2H(src), count);
  g_eax = dst;
  g_esp += 4u;
}

/* MSVC 6 _JumpToContinuation(target, pRN) (cdecl): unlinks the top exception
 * registration, switches to the frame that owns pRN and jumps to `target`.
 * A recompiled C function cannot be entered mid-body, so the owning frame's
 * host setjmp takes the jump (see sab_seh_resume_to). */
static inline _Noreturn void sab_rc_cxx_jump_to_continuation(void) {
  uint32_t target = sab_rd32(g_esp + 4u);
  uint32_t registration = sab_rd32(g_esp + 8u);
  sab_wr32(g_fs_base, sab_rd32(sab_rd32(g_fs_base)));
  g_eax = target;
  g_ebx = registration;
  sab_seh_resume_to(registration, target, sab_rd32(registration - 4u), registration + 0xCu);
}

/* A function that owns a C++ catch continuation leaves its host frame here
 * instead of a plain return. */
#define SAB_SEH_RET(hf) do { sab_seh_host_leave(&(hf)); return; } while (0)

#define SAB_RC_PUSH_IMM(v) sab_push((uint32_t)(int32_t)(int8_t)(uint8_t)(v))

/* ── Sub-register access ───────────────────────────────────────────────── */
#define LO8(r) ((uint8_t)((r) & 0xFFu))
#define HI8(r) ((uint8_t)(((r) >> 8) & 0xFFu))
#define LO16(r) ((uint16_t)((r) & 0xFFFFu))
#define SET_LO8(r, v) ((r) = ((r) & 0xFFFFFF00u) | ((uint32_t)(uint8_t)(v)))
#define SET_HI8(r, v) ((r) = ((r) & 0xFFFF00FFu) | (((uint32_t)(uint8_t)(v)) << 8))
#define SET_LO16(r, v) ((r) = ((r) & 0xFFFF0000u) | ((uint32_t)(uint16_t)(v)))

#define ZX8(v) ((uint32_t)(uint8_t)(v))
#define ZX16(v) ((uint32_t)(uint16_t)(v))
#define SX8(v) ((uint32_t)(int32_t)(int8_t)(v))
#define SX16(v) ((uint32_t)(int32_t)(int16_t)(v))

/* ── Guest memory helpers ──────────────────────────────────────────────── */
static inline uint64_t sab_rc_rd64(uint32_t va) {
    uint64_t v;
    memcpy(&v, SAB_G2H(va), 8);
    return v;
}

static inline void sab_rc_wr64(uint32_t va, uint64_t v) {
    memcpy(SAB_G2H(va), &v, 8);
}

static inline float sab_rc_rd_f32(uint32_t va) {
    float v;
    memcpy(&v, SAB_G2H(va), 4);
    return v;
}

static inline double sab_rc_rd_f64(uint32_t va) {
    double v;
    memcpy(&v, SAB_G2H(va), 8);
    return v;
}

static inline void sab_rc_wr_f32(uint32_t va, float v) {
    memcpy(SAB_G2H(va), &v, 4);
}

static inline void sab_rc_wr_f64(uint32_t va, double v) {
    memcpy(SAB_G2H(va), &v, 8);
}

/* 80-bit x87 value stored in a 10-byte guest slot.  On x86-64 Linux
 * sizeof(long double) is 16 with the value in the first 10 bytes, so the
 * copy below is exact.  `v` is initialised first so the six padding bytes do
 * not leak into the comparison/representation. */
static inline long double sab_rc_rd_f80(uint32_t va) {
    long double v = 0.0L;
    memcpy(&v, SAB_G2H(va), 10);
    return v;
}

static inline void sab_rc_wr_f80(uint32_t va, long double v) {
    memcpy(SAB_G2H(va), &v, 10);
}

#define MEM64(va) sab_rc_rd64(va)
#define SMEM8(va) ((int32_t)(int8_t)MEM8(va))
#define SMEM16(va) ((int32_t)(int16_t)MEM16(va))
#define SMEM32(va) ((int32_t)MEM32(va))
#define MEMF(va) sab_rc_rd_f32(va)
#define MEMD(va) sab_rc_rd_f64(va)
#define MEM80(va) sab_rc_rd_f80(va)

/* ── EFLAGS bits ───────────────────────────────────────────────────────── */
#define SAB_CF 0x0001u
#define SAB_PF 0x0004u
#define SAB_AF 0x0010u
#define SAB_ZF 0x0040u
#define SAB_SF 0x0080u
#define SAB_IF 0x0200u
#define SAB_DF 0x0400u
#define SAB_OF 0x0800u

#define SAB_RC_ARITH (SAB_CF | SAB_PF | SAB_AF | SAB_ZF | SAB_SF | SAB_OF)
#define SAB_RC_SZP (SAB_PF | SAB_ZF | SAB_SF)

static inline uint32_t sab_rc_parity(uint32_t x) {
    x &= 0xFFu;
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return (~x & 1u) ? SAB_PF : 0u;
}

#define SAB_RC_SZP_OF(r, bits)                                              \
    (((r) == 0u) ? SAB_ZF : 0u) |                                          \
        ((((r) >> ((bits) - 1)) & 1u) ? SAB_SF : 0u) |                     \
        sab_rc_parity(r)

/* ── Integer ALU ───────────────────────────────────────────────────────── */
#define SAB_RC_DEFINE_ADD(bits, mask)                                       \
    static inline uint32_t sab_rc_add##bits(uint32_t a, uint32_t b,         \
                                            uint32_t *f) {                  \
        uint32_t x = a & (mask), y = b & (mask);                            \
        uint64_t w = (uint64_t)x + (uint64_t)y;                             \
        uint32_t r = (uint32_t)w & (mask);                                  \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |               \
             ((w >> (bits)) ? SAB_CF : 0u) |                                \
             ((((x ^ r) & (y ^ r)) >> ((bits) - 1) & 1u) ? SAB_OF : 0u) |  \
             ((x ^ y ^ r) & 0x10u);                                         \
        return r;                                                           \
    }
SAB_RC_DEFINE_ADD(8, 0xFFu)
SAB_RC_DEFINE_ADD(16, 0xFFFFu)
SAB_RC_DEFINE_ADD(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_ADD

#define SAB_RC_DEFINE_SUB(bits, mask)                                       \
    static inline uint32_t sab_rc_sub##bits(uint32_t a, uint32_t b,         \
                                            uint32_t *f) {                  \
        uint32_t x = a & (mask), y = b & (mask);                            \
        uint32_t r = (x - y) & (mask);                                      \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |               \
             ((x < y) ? SAB_CF : 0u) |                                      \
             ((((x ^ y) & (x ^ r)) >> ((bits) - 1) & 1u) ? SAB_OF : 0u) |  \
             ((x ^ y ^ r) & 0x10u);                                         \
        return r;                                                           \
    }
SAB_RC_DEFINE_SUB(8, 0xFFu)
SAB_RC_DEFINE_SUB(16, 0xFFFFu)
SAB_RC_DEFINE_SUB(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_SUB

#define SAB_RC_DEFINE_ADC(bits, mask)                                       \
    static inline uint32_t sab_rc_adc##bits(uint32_t a, uint32_t b,         \
                                            uint32_t *f) {                  \
        uint32_t x = a & (mask), y = b & (mask);                            \
        uint32_t c = (*f & SAB_CF) ? 1u : 0u;                               \
        uint64_t w = (uint64_t)x + (uint64_t)y + c;                         \
        uint32_t r = (uint32_t)w & (mask);                                  \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |               \
             ((w > (mask)) ? SAB_CF : 0u) |                                 \
             ((((x ^ r) & (y ^ r)) >> ((bits) - 1) & 1u) ? SAB_OF : 0u) |  \
             ((x ^ y ^ r) & 0x10u);                                         \
        return r;                                                           \
    }
SAB_RC_DEFINE_ADC(8, 0xFFu)
SAB_RC_DEFINE_ADC(16, 0xFFFFu)
SAB_RC_DEFINE_ADC(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_ADC

#define SAB_RC_DEFINE_SBB(bits, mask)                                       \
    static inline uint32_t sab_rc_sbb##bits(uint32_t a, uint32_t b,         \
                                            uint32_t *f) {                  \
        uint32_t x = a & (mask), y = b & (mask);                            \
        uint64_t c = (*f & SAB_CF) ? 1u : 0u;                               \
        uint64_t sub = (uint64_t)y + c;                                     \
        uint32_t r = (uint32_t)((uint64_t)x - sub) & (mask);                \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |               \
             (((uint64_t)x < sub) ? SAB_CF : 0u) |                          \
             ((((x ^ y) & (x ^ r)) >> ((bits) - 1) & 1u) ? SAB_OF : 0u) |  \
             ((x ^ y ^ r) & 0x10u);                                         \
        return r;                                                           \
    }
SAB_RC_DEFINE_SBB(8, 0xFFu)
SAB_RC_DEFINE_SBB(16, 0xFFFFu)
SAB_RC_DEFINE_SBB(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_SBB

/* Logical ops clear CF and OF and leave AF undefined (0 here). */
#define SAB_RC_DEFINE_LOGIC(name, op, bits, mask)                           \
    static inline uint32_t sab_rc_##name##bits(uint32_t a, uint32_t b,      \
                                               uint32_t *f) {               \
        uint32_t r = ((a op b) & (mask));                                   \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits);                \
        return r;                                                           \
    }
SAB_RC_DEFINE_LOGIC(and, &, 8, 0xFFu)
SAB_RC_DEFINE_LOGIC(and, &, 16, 0xFFFFu)
SAB_RC_DEFINE_LOGIC(and, &, 32, 0xFFFFFFFFu)
SAB_RC_DEFINE_LOGIC(or, |, 8, 0xFFu)
SAB_RC_DEFINE_LOGIC(or, |, 16, 0xFFFFu)
SAB_RC_DEFINE_LOGIC(or, |, 32, 0xFFFFFFFFu)
SAB_RC_DEFINE_LOGIC(xor, ^, 8, 0xFFu)
SAB_RC_DEFINE_LOGIC(xor, ^, 16, 0xFFFFu)
SAB_RC_DEFINE_LOGIC(xor, ^, 32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_LOGIC

#define SAB_RC_DEFINE_TEST(bits, mask)                                      \
    static inline void sab_rc_test##bits(uint32_t a, uint32_t b,            \
                                         uint32_t *f) {                     \
        uint32_t r = ((a & b) & (mask));                                    \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits);                \
    }
SAB_RC_DEFINE_TEST(8, 0xFFu)
SAB_RC_DEFINE_TEST(16, 0xFFFFu)
SAB_RC_DEFINE_TEST(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_TEST

#define SAB_RC_DEFINE_CMP(bits, mask)                                       \
    static inline void sab_rc_cmp##bits(uint32_t a, uint32_t b,             \
                                        uint32_t *f) {                      \
        uint32_t x = a & (mask), y = b & (mask);                            \
        uint32_t r = (x - y) & (mask);                                      \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |               \
             ((x < y) ? SAB_CF : 0u) |                                      \
             ((((x ^ y) & (x ^ r)) >> ((bits) - 1) & 1u) ? SAB_OF : 0u) |  \
             ((x ^ y ^ r) & 0x10u);                                         \
    }
SAB_RC_DEFINE_CMP(8, 0xFFu)
SAB_RC_DEFINE_CMP(16, 0xFFFFu)
SAB_RC_DEFINE_CMP(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_CMP

/* INC/DEC preserve CF. */
#define SAB_RC_DEFINE_INCDEC(name, bits, mask, delta, is_inc)               \
    static inline uint32_t sab_rc_##name##bits(uint32_t a, uint32_t *f) {   \
        uint32_t x = a & (mask);                                            \
        uint32_t r = (x delta 1u) & (mask);                                 \
        uint32_t ovf;                                                       \
        if (is_inc)                                                         \
            ovf = (x == (mask)) ? SAB_OF : 0u;                              \
        else                                                                \
            ovf = (x == 0u) ? SAB_OF : 0u;                                  \
        *f = (*f & ~(SAB_RC_ARITH & ~SAB_CF)) | SAB_RC_SZP_OF(r, bits) |   \
             ovf | ((x ^ 1u ^ r) & 0x10u);                                 \
        return r;                                                           \
    }
SAB_RC_DEFINE_INCDEC(inc, 8, 0xFFu, +, 1)
SAB_RC_DEFINE_INCDEC(inc, 16, 0xFFFFu, +, 1)
SAB_RC_DEFINE_INCDEC(inc, 32, 0xFFFFFFFFu, +, 1)
SAB_RC_DEFINE_INCDEC(dec, 8, 0xFFu, -, 0)
SAB_RC_DEFINE_INCDEC(dec, 16, 0xFFFFu, -, 0)
SAB_RC_DEFINE_INCDEC(dec, 32, 0xFFFFFFFFu, -, 0)
#undef SAB_RC_DEFINE_INCDEC

#define SAB_RC_DEFINE_NEG(bits, mask)                                       \
    static inline uint32_t sab_rc_neg##bits(uint32_t a, uint32_t *f) {      \
        uint32_t x = a & (mask);                                            \
        uint32_t r = (0u - x) & (mask);                                     \
        *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |               \
             ((x != 0u) ? SAB_CF : 0u) |                                    \
             ((x == ((mask) - ((mask) >> 1))) ? SAB_OF : 0u) |             \
             ((x ^ r) & 0x10u);                                             \
        return r;                                                           \
    }
SAB_RC_DEFINE_NEG(8, 0xFFu)
SAB_RC_DEFINE_NEG(16, 0xFFFFu)
SAB_RC_DEFINE_NEG(32, 0xFFFFFFFFu)
#undef SAB_RC_DEFINE_NEG

/* ── Shifts and rotates ────────────────────────────────────────────────── */
static inline uint32_t sab_rc_mask(unsigned bits) {
    return bits >= 32u ? 0xFFFFFFFFu : ((1u << bits) - 1u);
}

static inline uint32_t sab_rc_shl(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    n &= 31u;
    if (n == 0u) return x;
    uint32_t r = n >= bits ? 0u : ((x << n) & mask);
    uint32_t cf = n < bits ? ((x >> (bits - n)) & 1u) : 0u;
    /* Intel calls OF undefined for counts above one; hardware still
     * computes MSB(result) ^ CF, and matching it costs one xor. */
    uint32_t of = ((((r >> (bits - 1)) & 1u) ^ cf) << 11);
    *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |
         (cf ? SAB_CF : 0u) | of;
    return r;
}

static inline uint32_t sab_rc_shr(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    n &= 31u;
    if (n == 0u) return x;
    uint32_t r = n >= bits ? 0u : (x >> n);
    uint32_t cf = n <= bits ? ((x >> (n - 1u)) & 1u) : 0u;
    uint32_t of = n == 1u ? ((x >> (bits - 1)) & 1u) << 11 : 0u;
    *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |
         (cf ? SAB_CF : 0u) | of;
    return r;
}

static inline uint32_t sab_rc_sar(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    uint32_t sign = (x >> (bits - 1)) & 1u;
    n &= 31u;
    if (n == 0u) return x;
    int32_t sx = (int32_t)(x << (32u - bits)) >> (32u - bits);
    uint32_t r = n >= bits ? (sign ? mask : 0u)
                           : ((uint32_t)(sx >> n) & mask);
    uint32_t cf = n < bits ? ((x >> (n - 1u)) & 1u) : sign;
    *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |
         (cf ? SAB_CF : 0u);
    return r;
}

static inline uint32_t sab_rc_rol(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    n &= 31u;
    if (n == 0u) return x;
    n %= bits;
    if (n == 0u) return x;
    uint32_t r = ((x << n) | (x >> (bits - n))) & mask;
    uint32_t cf = r & 1u;
    uint32_t of = (((r >> (bits - 1)) & 1u) ^ cf) << 11;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (cf ? SAB_CF : 0u) | of;
    return r;
}

static inline uint32_t sab_rc_ror(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    n &= 31u;
    if (n == 0u) return x;
    n %= bits;
    if (n == 0u) return x;
    uint32_t r = ((x >> n) | (x << (bits - n))) & mask;
    uint32_t cf = (r >> (bits - 1)) & 1u;
    uint32_t of = ((((r >> (bits - 1)) & 1u) ^
                    ((r >> (bits - 2)) & 1u)) << 11);
    *f = (*f & ~(SAB_CF | SAB_OF)) | (cf ? SAB_CF : 0u) | of;
    return r;
}

/* RCL/RCR rotate through the carry bit: the value is (bits+1) wide. */
static inline uint32_t sab_rc_rcl(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    n &= 31u;
    if (n == 0u) return x;
    unsigned width = bits + 1u;
    if (bits < 32u) n %= width;
    if (n == 0u) return x;
    uint64_t value = ((uint64_t)((*f & SAB_CF) ? 1u : 0u) << bits) | x;
    uint64_t full = bits >= 32u ? 0x1FFFFFFFFull : ((1ull << width) - 1ull);
    value = ((value << n) | (value >> (width - n))) & full;
    uint32_t cf = (uint32_t)((value >> bits) & 1u);
    uint32_t r = (uint32_t)value & mask;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (cf ? SAB_CF : 0u);
    return r;
}

static inline uint32_t sab_rc_rcr(uint32_t x, uint32_t n, unsigned bits,
                                  uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    x &= mask;
    n &= 31u;
    if (n == 0u) return x;
    unsigned width = bits + 1u;
    if (bits < 32u) n %= width;
    if (n == 0u) return x;
    uint64_t value = ((uint64_t)((*f & SAB_CF) ? 1u : 0u) << bits) | x;
    uint64_t full = bits >= 32u ? 0x1FFFFFFFFull : ((1ull << width) - 1ull);
    value = ((value >> n) | (value << (width - n))) & full;
    uint32_t cf = (uint32_t)((value >> bits) & 1u);
    uint32_t r = (uint32_t)value & mask;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (cf ? SAB_CF : 0u);
    return r;
}

static inline uint32_t sab_rc_shld(uint32_t dst, uint32_t src, uint32_t n,
                                   unsigned bits, uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    dst &= mask;
    src &= mask;
    n &= 31u;
    if (n == 0u) return dst;
    uint32_t r;
    uint32_t cf;
    if (n >= bits) {
        r = 0u;
        cf = 0u;
    } else {
        r = ((dst << n) | (src >> (bits - n))) & mask;
        cf = (dst >> (bits - n)) & 1u;
    }
    uint32_t of = n == 1u ? ((((r >> (bits - 1)) & 1u) ^ cf) << 11) : 0u;
    *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |
         (cf ? SAB_CF : 0u) | of;
    return r;
}

static inline uint32_t sab_rc_shrd(uint32_t dst, uint32_t src, uint32_t n,
                                   unsigned bits, uint32_t *f) {
    uint32_t mask = sab_rc_mask(bits);
    dst &= mask;
    src &= mask;
    n &= 31u;
    if (n == 0u) return dst;
    uint32_t r;
    uint32_t cf;
    if (n >= bits) {
        r = 0u;
        cf = 0u;
    } else {
        r = ((dst >> n) | (src << (bits - n))) & mask;
        cf = (dst >> (n - 1u)) & 1u;
    }
    uint32_t of = n == 1u ? (((dst >> (bits - 1)) & 1u) ? SAB_OF : 0u) : 0u;
    *f = (*f & ~SAB_RC_ARITH) | SAB_RC_SZP_OF(r, bits) |
         (cf ? SAB_CF : 0u) | of;
    return r;
}

/* ── Bit scan / bit test / byte swap ───────────────────────────────────── */
static inline uint32_t sab_rc_bsf(uint32_t x, unsigned bits, uint32_t *f) {
    x &= sab_rc_mask(bits);
    if (x == 0u) {
        *f |= SAB_ZF;
        return 0u;
    }
    *f &= ~SAB_ZF;
    return (uint32_t)__builtin_ctz(x);
}

static inline uint32_t sab_rc_bsr(uint32_t x, unsigned bits, uint32_t *f) {
    x &= sab_rc_mask(bits);
    if (x == 0u) {
        *f |= SAB_ZF;
        return 0u;
    }
    *f &= ~SAB_ZF;
    return 31u - (uint32_t)__builtin_clz(x);
}

static inline uint32_t sab_rc_bt_bit(uint32_t x, uint32_t bit) {
    return (x >> (bit & 31u)) & 1u;
}

/* BTS/BTR/BTC on a memory operand.  kind: 1=set, 2=reset, 3=complement. */
static inline uint32_t sab_rc_bt_modify(uint32_t value, uint32_t bit,
                                        unsigned kind, uint32_t *f) {
    uint32_t mask = 1u << (bit & 31u);
    *f = (*f & ~SAB_CF) | ((value & mask) ? SAB_CF : 0u);
    if (kind == 1u)
        value |= mask;
    else if (kind == 2u)
        value &= ~mask;
    else
        value ^= mask;
    return value;
}

static inline uint32_t sab_rc_bswap32(uint32_t v) {
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
}

/* ── Multiply / divide ────────────────────────────────────────────────── */
static inline uint32_t sab_rc_umul32(uint32_t a, uint32_t b, uint32_t *hi,
                                     uint32_t *f) {
    uint64_t p = (uint64_t)a * (uint64_t)b;
    *hi = (uint32_t)(p >> 32);
    *f = (*f & ~(SAB_CF | SAB_OF)) | (*hi ? (SAB_CF | SAB_OF) : 0u);
    return (uint32_t)p;
}

static inline uint32_t sab_rc_imul32(uint32_t a, uint32_t b, uint32_t *hi,
                                     uint32_t *f) {
    int64_t p = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
    uint32_t lo = (uint32_t)p;
    *hi = (uint32_t)((uint64_t)p >> 32);
    int overflow = (int64_t)(int32_t)lo != p;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (overflow ? (SAB_CF | SAB_OF) : 0u);
    return lo;
}

static inline uint32_t sab_rc_umul16(uint32_t a, uint32_t b, uint32_t *hi,
                                     uint32_t *f) {
    uint32_t p = (a & 0xFFFFu) * (b & 0xFFFFu);
    *hi = (p >> 16) & 0xFFFFu;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (*hi ? (SAB_CF | SAB_OF) : 0u);
    return p & 0xFFFFu;
}

static inline uint32_t sab_rc_imul16(uint32_t a, uint32_t b, uint32_t *hi,
                                     uint32_t *f) {
    int32_t p = (int32_t)(int16_t)a * (int32_t)(int16_t)b;
    uint32_t lo = (uint32_t)p & 0xFFFFu;
    *hi = ((uint32_t)p >> 16) & 0xFFFFu;
    int overflow = (int32_t)(int16_t)lo != p;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (overflow ? (SAB_CF | SAB_OF) : 0u);
    return lo;
}

static inline uint32_t sab_rc_umul8(uint32_t a, uint32_t b, uint32_t *hi,
                                    uint32_t *f) {
    uint32_t p = (a & 0xFFu) * (b & 0xFFu);
    *hi = (p >> 8) & 0xFFu;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (*hi ? (SAB_CF | SAB_OF) : 0u);
    return p & 0xFFu;
}

static inline uint32_t sab_rc_imul8(uint32_t a, uint32_t b, uint32_t *hi,
                                    uint32_t *f) {
    int32_t p = (int32_t)(int8_t)a * (int32_t)(int8_t)b;
    uint32_t lo = (uint32_t)p & 0xFFu;
    *hi = ((uint32_t)p >> 8) & 0xFFu;
    int overflow = (int32_t)(int8_t)lo != p;
    *f = (*f & ~(SAB_CF | SAB_OF)) | (overflow ? (SAB_CF | SAB_OF) : 0u);
    return lo;
}

/* 1 = divide error, 2 = quotient overflow. */
static inline int sab_rc_udiv32(uint32_t hi, uint32_t lo, uint32_t divisor,
                                uint32_t *q, uint32_t *r) {
    if (divisor == 0u) return 1;
    uint64_t n = ((uint64_t)hi << 32) | lo;
    uint64_t qq = n / divisor;
    if (qq > 0xFFFFFFFFu) return 2;
    *q = (uint32_t)qq;
    *r = (uint32_t)(n % divisor);
    return 0;
}

static inline int sab_rc_idiv32(uint32_t hi, uint32_t lo, uint32_t divisor,
                                uint32_t *q, uint32_t *r) {
    if (divisor == 0u) return 1;
    int64_t n = (int64_t)(((uint64_t)hi << 32) | lo);
    int64_t d = (int32_t)divisor;
    if (d == 0) return 1;
    if (n == INT64_MIN && d == -1) return 2;
    int64_t qq = n / d;
    if (qq < INT32_MIN || qq > INT32_MAX) return 2;
    *q = (uint32_t)qq;
    *r = (uint32_t)(n % d);
    return 0;
}

/* AAM/AAD/AAA/AAS/DAA/DAS: BCD adjust instructions, kept in helpers because
 * they read and write several flags at once.  None of them is common, but the
 * image contains a handful (MSVC CRT decimal conversions). */
static inline void sab_rc_daa(uint32_t *eax, uint32_t *f) {
    uint32_t al = *eax & 0xFFu;
    uint32_t old_al = al;
    uint32_t old_cf = *f & SAB_CF;
    uint32_t old_af = *f & SAB_AF;
    *f &= ~(SAB_CF | SAB_AF);
    if ((al & 0x0Fu) > 9u || old_af) {
        al += 6u;
        *f |= SAB_AF;
    }
    if (old_al > 0x99u || old_cf) {
        al += 0x60u;
        *f |= SAB_CF;
    }
    al &= 0xFFu;
    *f = (*f & ~SAB_RC_SZP) | (al == 0 ? SAB_ZF : 0u) |
         ((al & 0x80u) ? SAB_SF : 0u) | sab_rc_parity(al);
    *eax = (*eax & 0xFFFFFF00u) | al;
}

static inline void sab_rc_das(uint32_t *eax, uint32_t *f) {
    uint32_t al = *eax & 0xFFu;
    uint32_t old_al = al;
    uint32_t old_cf = *f & SAB_CF;
    uint32_t old_af = *f & SAB_AF;
    *f &= ~(SAB_CF | SAB_AF);
    if ((al & 0x0Fu) > 9u || old_af) {
        al -= 6u;
        *f |= SAB_AF;
    }
    if (old_al > 0x99u || old_cf) {
        al -= 0x60u;
        *f |= SAB_CF;
    }
    al &= 0xFFu;
    *f = (*f & ~SAB_RC_SZP) | (al == 0 ? SAB_ZF : 0u) |
         ((al & 0x80u) ? SAB_SF : 0u) | sab_rc_parity(al);
    *eax = (*eax & 0xFFFFFF00u) | al;
}

static inline void sab_rc_aaa(uint32_t *eax, uint32_t *f) {
    uint32_t al = *eax & 0xFFu;
    uint32_t ax = *eax & 0xFFFFu;
    if ((al & 0x0Fu) > 9u || (*f & SAB_AF)) {
        ax += 0x106u;
        *f |= SAB_AF | SAB_CF;
    } else {
        *f &= ~(SAB_AF | SAB_CF);
    }
    ax &= 0xFFFFu;
    *f = (*f & ~SAB_RC_SZP) | (ax == 0 ? SAB_ZF : 0u) |
         (ax & 0x8000u ? SAB_SF : 0u) | sab_rc_parity(ax);
    *eax = (*eax & 0xFFFF0000u) | ax;
}

static inline void sab_rc_aas(uint32_t *eax, uint32_t *f) {
    uint32_t al = *eax & 0xFFu;
    uint32_t ax = *eax & 0xFFFFu;
    if ((al & 0x0Fu) > 9u || (*f & SAB_AF)) {
        ax -= 0x106u;
        *f |= SAB_AF | SAB_CF;
    } else {
        *f &= ~(SAB_AF | SAB_CF);
    }
    ax &= 0xFFFFu;
    *f = (*f & ~SAB_RC_SZP) | (ax == 0 ? SAB_ZF : 0u) |
         (ax & 0x8000u ? SAB_SF : 0u) | sab_rc_parity(ax);
    *eax = (*eax & 0xFFFF0000u) | ax;
}

static inline void sab_rc_aam(uint32_t *eax, uint32_t base, uint32_t *f) {
    uint32_t al = *eax & 0xFFu;
    uint32_t ah = base ? al / base : 0u;
    al = base ? al % base : 0u;
    *eax = (*eax & 0xFFFF0000u) | ((ah & 0xFFu) << 8) | (al & 0xFFu);
    *f = (*f & ~SAB_RC_SZP) | (al == 0 ? SAB_ZF : 0u) |
         ((al & 0x80u) ? SAB_SF : 0u) | sab_rc_parity(al);
}

static inline void sab_rc_aad(uint32_t *eax, uint32_t base, uint32_t *f) {
    uint32_t al = *eax & 0xFFu;
    uint32_t ah = (*eax >> 8) & 0xFFu;
    al = (al + ah * base) & 0xFFu;
    *eax = (*eax & 0xFFFF0000u) | al;
    *f = (*f & ~SAB_RC_SZP) | (al == 0 ? SAB_ZF : 0u) |
         ((al & 0x80u) ? SAB_SF : 0u) | sab_rc_parity(al);
}

/* ── x87 FPU state ─────────────────────────────────────────────────────── */
extern uint32_t sab_rc_ebp;
extern long double sab_rc_fp_stack[8];
extern int sab_rc_fp_top;
extern uint16_t sab_rc_fp_cw;
extern uint16_t sab_rc_fp_sw;

#define SAB_FP(i) (*sab_rc_fp_slot(i))

static inline long double *sab_rc_fp_slot(int index) {
    return &sab_rc_fp_stack[(sab_rc_fp_top + index) & 7];
}

static inline void sab_rc_fp_push(long double value) {
    sab_rc_fp_top = (sab_rc_fp_top - 1) & 7;
    sab_rc_fp_stack[sab_rc_fp_top] = value;
}

static inline void sab_rc_fp_pop(void) {
    sab_rc_fp_top = (sab_rc_fp_top + 1) & 7;
}

static inline unsigned sab_rc_fp_rc(void) {
    return (unsigned)((sab_rc_fp_cw >> 10) & 3u);
}

/* Round to the precision selected by the control word.  x87 rounds the
 * significand, keeping the exponent range; a plain cast would overflow or
 * flush values that the hardware keeps. */
static inline long double sab_rc_fp_pc(long double value) {
    unsigned pc = (unsigned)((sab_rc_fp_cw >> 8) & 3u);
    if (pc == 3u || pc == 1u || !isfinite(value) || value == 0.0L)
        return value;
    unsigned bits = pc == 0u ? 24u : 53u;
    int exponent;
    long double fraction = frexpl(fabsl(value), &exponent);
    long double scaled = ldexpl(fraction, (int)bits);
    long double rounded;
    switch (sab_rc_fp_rc()) {
    case 1u:
        rounded = floorl(scaled);
        break;
    case 2u:
        rounded = ceill(scaled);
        break;
    case 3u:
        rounded = truncl(scaled);
        break;
    default: {
        long double low = floorl(scaled);
        long double frac = scaled - low;
        rounded = low;
        if (frac > 0.5L ||
            (frac == 0.5L && fmodl(low, 2.0L) != 0.0L))
            rounded = low + 1.0L;
        break;
    }
    }
    return copysignl(ldexpl(rounded, exponent - (int)bits), value);
}

static inline float sab_rc_fp_store32(long double value) {
    unsigned rc = sab_rc_fp_rc();
    if (rc == 0u)
        return (float)value;
    int old = fegetround();
    if (old < 0)
        return (float)value;
    static const int modes[4] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD,
                                 FE_TOWARDZERO};
    fesetround(modes[rc]);
    float result = (float)value;
    fesetround(old);
    return result;
}

static inline double sab_rc_fp_store64(long double value) {
    unsigned rc = sab_rc_fp_rc();
    if (rc == 0u)
        return (double)value;
    int old = fegetround();
    if (old < 0)
        return (double)value;
    static const int modes[4] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD,
                                 FE_TOWARDZERO};
    fesetround(modes[rc]);
    double result = (double)value;
    fesetround(old);
    return result;
}

static inline long double sab_rc_fp_round(long double value) {
    if (!isfinite(value))
        return value;
    switch (sab_rc_fp_rc()) {
    case 1u:
        return floorl(value);
    case 2u:
        return ceill(value);
    case 3u:
        return truncl(value);
    default: {
        long double low = floorl(value);
        long double frac = value - low;
        long double result = low;
        if (frac > 0.5L ||
            (frac == 0.5L && fmodl(low, 2.0L) != 0.0L))
            result = low + 1.0L;
        if (result == 0.0L)
            return copysignl(0.0L, value);
        return result;
    }
    }
}

static inline int64_t sab_rc_fp_to_int(long double value, unsigned bits) {
    long double rounded = sab_rc_fp_round(value);
    long double limit = ldexpl(1.0L, (int)bits - 1);
    if (!isfinite(rounded) || rounded < -limit || rounded >= limit)
        return bits == 64u ? INT64_MIN
                           : -(int64_t)((uint64_t)1 << (bits - 1u));
    return (int64_t)rounded;
}

/* Compare and publish the three x87 condition bits (C3/C2/C0). */
static inline int sab_rc_fp_compare(long double a, long double b) {
    int result;
    if (isnan(a) || isnan(b)) {
        sab_rc_fp_sw = (uint16_t)((sab_rc_fp_sw & ~0x4500u) | 0x4500u);
        result = 2;
    } else if (a < b) {
        sab_rc_fp_sw = (uint16_t)((sab_rc_fp_sw & ~0x4500u) | 0x0100u);
        result = -1;
    } else if (a > b) {
        sab_rc_fp_sw = (uint16_t)(sab_rc_fp_sw & ~0x4500u);
        result = 1;
    } else {
        sab_rc_fp_sw = (uint16_t)((sab_rc_fp_sw & ~0x4500u) | 0x4000u);
        result = 0;
    }
    return result;
}

static inline uint16_t sab_rc_fp_status(void) {
    return (uint16_t)(((sab_rc_fp_top & 7) << 11) | sab_rc_fp_sw);
}

static inline void sab_rc_fp_set_flags(uint32_t *f, int comparison) {
    *f &= ~(SAB_CF | SAB_ZF | SAB_PF);
    if (comparison == 2) {
        *f |= SAB_CF | SAB_ZF | SAB_PF;
    } else if (comparison < 0) {
        *f |= SAB_CF;
    } else if (comparison == 0) {
        *f |= SAB_ZF;
    }
}

static inline uint16_t sab_rc_fp_xam(long double value) {
    uint16_t result;
    if (isnan(value))
        result = 0x0100u;
    else if (isinf(value))
        result = 0x0500u;
    else if (value == 0.0L)
        result = 0x4000u;
    else
        result = 0x0400u;
    if (signbit(value))
        result = (uint16_t)(result | 0x0200u);
    return result;
}

/* Environment save/restore (used by the CRT's floating-point helpers).
 * The 32-bit protected-mode layout is 28 bytes; FNSAVE also stores eight
 * 10-byte registers and resets the stack.  Our model keeps long doubles, whose
 * first 10 bytes are the x87 encoding on x86-64. */
static inline void sab_rc_fp_save_env(uint32_t va, int full) {
    MEM16(va + 0) = sab_rc_fp_cw;
    MEM16(va + 4) = sab_rc_fp_status();
    MEM16(va + 8) = 0;
    MEM32(va + 12) = 0;
    MEM32(va + 16) = 0;
    MEM32(va + 20) = 0;
    MEM32(va + 24) = 0;
    if (full) {
        for (int i = 0; i < 8; ++i) {
            long double value = sab_rc_fp_stack[i];
            uint8_t bytes[10] = {0};
            memcpy(bytes, &value, 10);
            memcpy(SAB_G2H(va + 28 + 10 * i), bytes, 10);
        }
    }
}

static inline void sab_rc_fp_restore_env(uint32_t va, int full) {
    sab_rc_fp_cw = MEM16(va + 0);
    uint16_t status = MEM16(va + 4);
    sab_rc_fp_sw = (uint16_t)(status & 0x4700u);
    if (full) {
        for (int i = 0; i < 8; ++i) {
            long double value = 0.0L;
            memcpy(&value, SAB_G2H(va + 28 + 10 * i), 10);
            sab_rc_fp_stack[i] = value;
        }
    }
}

/* ── SSE state (MSVC 6 rarely emits it; modelled for completeness) ────── */
typedef union sab_rc_xmm {
    float f[4];
    double d[2];
    uint32_t u[4];
    uint64_t q[2];
} sab_rc_xmm;

extern sab_rc_xmm sab_rc_xmm_regs[8];

static inline sab_rc_xmm sab_rc_xmm_load(uint32_t va) {
    sab_rc_xmm r;
    r.u[0] = MEM32(va);
    r.u[1] = MEM32(va + 4);
    r.u[2] = MEM32(va + 8);
    r.u[3] = MEM32(va + 12);
    return r;
}

static inline void sab_rc_xmm_store(uint32_t va, sab_rc_xmm v) {
    MEM32(va) = v.u[0];
    MEM32(va + 4) = v.u[1];
    MEM32(va + 8) = v.u[2];
    MEM32(va + 12) = v.u[3];
}

static inline sab_rc_xmm sab_rc_xmm_xor(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] ^ b.u[i];
    return r;
}

static inline sab_rc_xmm sab_rc_xmm_and(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] & b.u[i];
    return r;
}

static inline sab_rc_xmm sab_rc_xmm_or(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.u[i] = a.u[i] | b.u[i];
    return r;
}

static inline sab_rc_xmm sab_rc_xmm_addps(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.f[i] = a.f[i] + b.f[i];
    return r;
}

static inline sab_rc_xmm sab_rc_xmm_subps(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.f[i] = a.f[i] - b.f[i];
    return r;
}

static inline sab_rc_xmm sab_rc_xmm_mulps(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.f[i] = a.f[i] * b.f[i];
    return r;
}

static inline sab_rc_xmm sab_rc_xmm_divps(sab_rc_xmm a, sab_rc_xmm b) {
    sab_rc_xmm r;
    for (int i = 0; i < 4; ++i) r.f[i] = a.f[i] / b.f[i];
    return r;
}

static inline uint32_t sab_rc_comiss(long double a, long double b,
                                     uint32_t *f) {
    *f &= ~(SAB_CF | SAB_ZF | SAB_PF);
    if (isnan(a) || isnan(b)) {
        *f |= SAB_CF | SAB_ZF | SAB_PF;
    } else if (a < b) {
        *f |= SAB_CF;
    } else if (a == b) {
        *f |= SAB_ZF;
    }
    return 0u;
}

#ifdef __cplusplus
}
#endif
#endif /* SAB_RECOMP_HELPERS_H */
