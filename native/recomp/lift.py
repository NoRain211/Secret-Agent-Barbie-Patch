"""x86 -> C instruction lifter.

The register model, flag handling, call/tail-call stack discipline and x87
approach follow xboxrecomp's documented design (MIT License, Copyright (c)
2026 sp00nz).  The implementation here is tailored to the guest.h contract and
uses an explicit EFLAGS word instead of xboxrecomp's pattern-matched snapshots;
the vendored disassembler is in `disasm.py`.

The model follows native/DESIGN.md and the xboxrecomp register model:

* ``eax``/``ecx``/``edx``/``ebx``/``esi``/``edi``/``esp`` are the ``g_*``
  globals; ``ebp`` is a local per generated function.  A generated ``g_ebp``
  bridge carries the caller's frame into frameless bodies and adjustor thunks.
* guest memory is addressed by 32-bit VAs through ``MEM8/16/32``; ``fs:`` is
  ``g_fs_base + offset``.
* every flag-setting instruction updates a function-local ``fl`` with the
  architectural EFLAGS bits, so a later ``jcc``/``setcc``/``cmovcc`` needs no
  cross-block dataflow.
* x87 state is global: MSVC returns floats in st(0) and a callee's result must
  survive into its caller.
* indirect calls go through ``sab_icall`` after pushing the return address;
  direct calls to generated functions are plain C calls.
"""

from __future__ import annotations

import re

from dataclasses import dataclass, field
from typing import Optional

from .cfg import FunctionCFG
from .disasm import Instruction, Operand
from .pe import PEImage

_REG32 = {
    "eax": "eax",
    "ebx": "ebx",
    "ecx": "ecx",
    "edx": "edx",
    "esi": "esi",
    "edi": "edi",
    "ebp": "ebp",
    "esp": "esp",
}
_REG16 = {
    "ax": "eax",
    "bx": "ebx",
    "cx": "ecx",
    "dx": "edx",
    "si": "esi",
    "di": "edi",
    "bp": "ebp",
    "sp": "esp",
}
_REG8 = {
    "al": ("eax", 0),
    "ah": ("eax", 8),
    "bl": ("ebx", 0),
    "bh": ("ebx", 8),
    "cl": ("ecx", 0),
    "ch": ("ecx", 8),
    "dl": ("edx", 0),
    "dh": ("edx", 8),
}
_SEGMENT = {"cs", "ds", "es", "fs", "gs", "ss"}


def _imm(value: int, width: int = 32) -> str:
    mask = (1 << width) - 1 if width < 32 else 0xFFFFFFFF
    value &= mask
    if value == 0:
        return "0"
    if value < 10:
        return str(value)
    if value <= 0x7FFFFFFF:
        return f"0x{value:X}u"
    return f"0x{value:08X}u"


def _signed_imm(value: int) -> str:
    if value == 0:
        return ""
    if value < 0:
        return f" - 0x{-value:X}"
    if value < 10:
        return f" + {value}"
    return f" + 0x{value:X}"


@dataclass
class LiftResult:
    text: str
    unsupported: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)
    instructions: int = 0


@dataclass
class _Ctx:
    cfg: FunctionCFG
    lines: list[str] = field(default_factory=list)
    unsupported: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)


# Well-known MSVC 6 runtime routines replaced by host implementations instead
# of being translated. VC6 memcpy/memmove (memcpy.asm) copy their tail bytes
# through jump tables embedded in the code, which static discovery cannot
# fully recover; both are overlap-safe, so one host memmove serves both.
# Matched by the exact entry bytes; the helper lives in recomp_helpers.h.
HOST_REPLACEMENTS: dict[bytes, str] = {
    # push ebp; mov ebp,esp; push edi; push esi; mov esi,[ebp+0C];
    # mov ecx,[ebp+10]; mov edi,[ebp+08]
    bytes.fromhex("558bec57568b750c8b4d108b7d08"): "sab_rc_host_memmove",
    # _JumpToContinuation(target, pRN): push ebp; mov ebp,esp; ... mov
    # esp,[ebx-4]; mov ebp,[ebp-4]; jmp eax
    bytes.fromhex("558bec515356578b450c83c00c8945fc648b1d000000008b0364a3"
                  "000000008b45088b5d0c8b63fc8b6dfcffe0"): "sab_rc_cxx_jump_to_continuation",
}


class Lifter:
    def __init__(
        self,
        image: PEImage,
        functions: dict[int, FunctionCFG],
        *,
        seh_prologs: Optional[set[int]] = None,
        seh_epilog: Optional[int] = None,
    ):
        self.image = image
        self.functions = functions
        self.emitted = set(functions)
        self.seh_prologs = set(seh_prologs or ())
        self.seh_epilog = seh_epilog
        self.seh_helpers = self.seh_prologs | (
            {seh_epilog} if seh_epilog is not None else set()
        )
        self.unsupported_instructions: dict[str, int] = {}

    # ── public ──────────────────────────────────────────────────────────
    def host_replacement(self, start: int) -> Optional[str]:
        if self.image is None:  # snippet tests lift raw code without a PE
            return None
        for signature, helper in HOST_REPLACEMENTS.items():
            if self.image.read(start, len(signature)) == signature:
                return helper
        return None

    def lift(self, cfg: FunctionCFG) -> LiftResult:
        ctx = _Ctx(cfg)
        start = cfg.start
        helper = self.host_replacement(start)
        if helper is not None:
            text = (f"/* 0x{start:08X}: MSVC runtime routine, host implementation */\n"
                    f"void sub_{start:08X}(void)\n{{\n    {helper}();\n}}\n")
            return LiftResult(text=text, unsupported=[], warnings=[], instructions=0)
        ctx.lines.append(f"/* 0x{start:08X}..0x{cfg.end:08X} "
                         f"({cfg.size} bytes, {len(cfg.instructions)} insns) */")
        ctx.lines.append(f"void sub_{start:08X}(void)")
        ctx.lines.append("{")
        ctx.lines.append("    uint32_t ebp = sab_rc_ebp;")
        ctx.lines.append("    uint32_t fl = 0x202u; /* IF | reserved */")
        ctx.lines.append("    (void)ebp;")
        ctx.lines.append("    (void)fl;")
        # A function that owns C++ catch continuations gets a host setjmp: the
        # CRT jumps into the middle of it, which C can only do by re-entering
        # at a label.
        owner = bool(cfg.resume_targets)
        seh_insert_at = len(ctx.lines)

        # Labels are addresses that some local branch names.
        label_targets = set(cfg.leaders)
        for insn in cfg.instructions.values():
            if insn.jump_target is not None and insn.jump_target in cfg.instructions:
                label_targets.add(insn.jump_target)

        addresses = sorted(cfg.instructions)
        # An instruction that can continue (anything but ret/jmp/...) must
        # reach its end address even when the next lifted instruction is
        # elsewhere: a not-taken jcc, or code running into a block placed
        # later in the function or into the start of another function.
        next_address = {a: (addresses[i + 1] if i + 1 < len(addresses) else None)
                        for i, a in enumerate(addresses)}
        for address in addresses:
            insn = cfg.instructions[address]
            if (self._continues(insn) and insn.end_address != next_address[address]
                    and insn.end_address in cfg.instructions):
                label_targets.add(insn.end_address)

        if owner:
            cases = [f"        case 0x{a:08X}u: goto loc_{a:08X};"
                     for a in sorted(label_targets) if a in cfg.instructions]
            ctx.lines[seh_insert_at:seh_insert_at] = [
                "    struct sab_seh_host_frame _seh;",
                f"    if (SAB_SEH_TRY(_seh, 0x{start:08X}u)) {{",
                "        esp = sab_seh_resume_esp();",
                "        ebp = sab_seh_resume_ebp();",
                "        g_seh_ebp = ebp;",
                "        sab_rc_ebp = ebp;",
                "        switch (sab_seh_resume_eip()) {",
                *cases,
                "        default:",
                '            sab_fatal("SEH resume to unknown EIP 0x%08x", sab_seh_resume_eip());',
                "        }",
                "    }",
            ]

        for address in addresses:
            insn = cfg.instructions[address]
            if address in label_targets:
                ctx.lines.append(f"loc_{address:08X}: ;")
            try:
                body = self._lift_insn(insn, ctx)
            except Exception as exc:  # pragma: no cover - defensive
                message = f"{insn.mnemonic} {insn.op_str} at 0x{address:08X}: {exc}"
                ctx.unsupported.append(message)
                ctx.warnings.append("lifter exception: " + message)
                body = [f'sab_unimplemented("lifter exception: {message}");']
            if owner:
                body = [re.sub(r"\breturn;", "SAB_SEH_RET(_seh);", line) for line in body]
                if insn.mnemonic == "call" and insn.call_target in self.seh_prologs:
                    # The prolog just installed the registration at fs:[0].
                    body.append("sab_seh_host_bind(&_seh);")
            if body:
                ctx.lines.extend("    " + line for line in body)
            if self._continues(insn) and insn.end_address != next_address[address]:
                tail = self._fall_through(insn.end_address, start, ctx)
                if owner:
                    tail = [re.sub(r"\breturn;", "SAB_SEH_RET(_seh);", line) for line in tail]
                ctx.lines.extend("    " + line for line in tail)
        ctx.lines.append("}")

        text = "\n".join(ctx.lines) + "\n"
        return LiftResult(
            text=text,
            unsupported=ctx.unsupported,
            warnings=ctx.warnings,
            instructions=len(addresses),
        )

    # ── operand helpers ─────────────────────────────────────────────────
    @staticmethod
    def _reg_width(name: str) -> Optional[int]:
        if name in _REG32:
            return 4
        if name in _REG16:
            return 2
        if name in _REG8:
            return 1
        return None

    def _op_width(self, op: Operand) -> int:
        if op.type == "mem":
            return op.mem_size or 4
        if op.type == "reg":
            width = self._reg_width(op.reg or "")
            return width or 4
        return 4

    def _read_reg(self, name: str, width: int) -> str:
        name = name.lower()
        if name in _REG8 and width == 1:
            base, shift = _REG8[name]
            return f"HI8({base})" if shift else f"LO8({base})"
        if name in _REG16 and width == 2:
            return f"LO16({_REG16[name]})"
        if name in _REG32:
            return name
        if name in _REG16:
            return f"LO16({_REG16[name]})"
        if name in _REG8:
            base, shift = _REG8[name]
            return f"HI8({base})" if shift else f"LO8({base})"
        raise ValueError(f"unsupported register {name!r}")

    def _write_reg(self, name: str, expr: str, width: int, *, publish_ebp=True) -> list[str]:
        name = name.lower()
        if name in _REG8 and width == 1:
            base, shift = _REG8[name]
            macro = "SET_HI8" if shift else "SET_LO8"
            return [f"{macro}({base}, {expr});"]
        if name in _REG16 and width == 2:
            base = _REG16[name]
            publish = ["sab_rc_ebp = ebp;"] if base == "ebp" and publish_ebp else []
            return publish + [f"SET_LO16({base}, {expr});"]
        if name in _REG32:
            publish = ["sab_rc_ebp = ebp;"] if name == "ebp" and publish_ebp else []
            return publish + [f"{name} = {expr};"]
        if name in ("fs", "gs", "cs", "ds", "es", "ss"):
            return [f"/* mov {name}, ... ignored */"]
        raise ValueError(f"unsupported register {name!r}")

    def _mem_addr(self, op: Operand) -> str:
        parts: list[str] = []
        if op.mem_seg == "fs":
            parts.append("g_fs_base")
        elif op.mem_seg in ("gs", "cs", "ds", "es", "ss", "fs"):
            # Flat 32-bit model; only fs has a non-zero base.
            if op.mem_seg == "fs":
                parts.append("g_fs_base")
        if op.mem_base:
            parts.append(self._read_reg(op.mem_base, 4 if not op.mem_scale else 4))
        if op.mem_index:
            idx = self._read_reg(op.mem_index, 4)
            if op.mem_scale and op.mem_scale > 1:
                idx = f"{idx} * {op.mem_scale}"
            parts.append(idx)
        if op.mem_disp:
            parts.append(_signed_imm(op.mem_disp).strip())
            if parts[-1].startswith("+"):
                parts[-1] = parts[-1][1:].strip()
            elif parts[-1].startswith("-"):
                parts[-1] = parts[-1]
        if not parts:
            return "0"
        # Join, keeping signs readable.
        text = parts[0]
        for part in parts[1:]:
            if part.startswith("-"):
                text += " " + part
            else:
                text += " + " + part
        return text

    def _mem_read(self, op: Operand) -> str:
        size = op.mem_size or 4
        addr = self._mem_addr(op)
        if size == 1:
            return f"MEM8({addr})"
        if size == 2:
            return f"MEM16({addr})"
        if size == 4:
            return f"MEM32({addr})"
        if size == 8:
            return f"MEM64({addr})"
        raise ValueError(f"unsupported memory size {size}")

    def _read(self, op: Operand, width: Optional[int] = None) -> str:
        if op.type == "reg":
            if op.reg and op.reg.startswith("xmm"):
                return self._xmm(op.reg)
            if (op.reg or "").lower() in _SEGMENT:
                # Segment selectors are not part of the flat guest model.
                return "0"
            w = width or self._op_width(op)
            return self._read_reg(op.reg or "", w)
        if op.type == "imm":
            return _imm(op.imm or 0, (width or 4) * 8)
        if op.type == "mem":
            return self._mem_read(op)
        raise ValueError(f"unsupported operand {op.type}")

    def _write(self, op: Operand, expr: str, width: Optional[int] = None) -> list[str]:
        w = width or self._op_width(op)
        if op.type == "reg":
            return self._write_reg(op.reg or "", expr, w)
        if op.type == "mem":
            addr = self._mem_addr(op)
            if w == 1:
                return [f"MEM8({addr}) = (uint8_t)({expr});"]
            if w == 2:
                return [f"MEM16({addr}) = (uint16_t)({expr});"]
            if w == 4:
                return [f"MEM32({addr}) = (uint32_t)({expr});"]
            if w == 8:
                return [f"sab_rc_wr64({addr}, (uint64_t)({expr}));"]
            raise ValueError(f"unsupported store width {w}")
        raise ValueError(f"cannot write {op.type}")

    @staticmethod
    def _xmm(name: str) -> str:
        suffix = name.lower().replace("xmm", "")
        return f"sab_rc_xmm_regs[{suffix}]"

    @staticmethod
    def _st_index(name: str) -> int:
        text = name.lower()
        if "(" in text:
            return int(text.split("(")[1].split(")")[0])
        if text.startswith("st"):
            return int(text[2:] or 0)
        return 0

    def _fp(self, index: int) -> str:
        return f"SAB_FP({index})"

    # ── conditions ──────────────────────────────────────────────────────
    @staticmethod
    def _cond(mnemonic: str) -> Optional[str]:
        m = mnemonic.removeprefix("j").removeprefix("set").removeprefix("cmov")
        table = {
            "e": "fl & SAB_ZF", "z": "fl & SAB_ZF",
            "ne": "!(fl & SAB_ZF)", "nz": "!(fl & SAB_ZF)",
            "b": "fl & SAB_CF", "nae": "fl & SAB_CF", "c": "fl & SAB_CF",
            "ae": "!(fl & SAB_CF)", "nb": "!(fl & SAB_CF)",
            "nc": "!(fl & SAB_CF)",
            "be": "(fl & (SAB_CF | SAB_ZF))", "na": "(fl & (SAB_CF | SAB_ZF))",
            "a": "!(fl & (SAB_CF | SAB_ZF))", "nbe": "!(fl & (SAB_CF | SAB_ZF))",
            "s": "fl & SAB_SF", "ns": "!(fl & SAB_SF)",
            "o": "fl & SAB_OF", "no": "!(fl & SAB_OF)",
            "p": "fl & SAB_PF", "pe": "fl & SAB_PF",
            "np": "!(fl & SAB_PF)", "po": "!(fl & SAB_PF)",
            "l": "((!!(fl & SAB_SF)) != (!!(fl & SAB_OF)))",
            "nge": "((!!(fl & SAB_SF)) != (!!(fl & SAB_OF)))",
            "ge": "((!!(fl & SAB_SF)) == (!!(fl & SAB_OF)))",
            "nl": "((!!(fl & SAB_SF)) == (!!(fl & SAB_OF)))",
            "le": "((fl & SAB_ZF) || ((!!(fl & SAB_SF)) != (!!(fl & SAB_OF))))",
            "ng": "((fl & SAB_ZF) || ((!!(fl & SAB_SF)) != (!!(fl & SAB_OF))))",
            "g": "(!(fl & SAB_ZF) && ((!!(fl & SAB_SF)) == (!!(fl & SAB_OF))))",
            "nle": "(!(fl & SAB_ZF) && ((!!(fl & SAB_SF)) == (!!(fl & SAB_OF))))",
        }
        if m in table:
            return table[m]
        # setcc/cmovcc mnemonics that include the "j" are handled above; the
        # two forms with an explicit type suffix are not used on i386.
        return None

    # ── top-level instruction dispatch ──────────────────────────────────
    def _lift_insn(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands

        if m.startswith("lock "):
            m = m[5:]
            insn.mnemonic = m
        if m in ("nop", "pause", "prefetch", "prefetchnta", "prefetcht0",
                 "prefetcht1", "prefetcht2", "fwait", "wait"):
            return []

        # --- repeat-prefixed and bare string instructions ---
        if self._string_kind(insn) is not None:
            return self._lift_string(insn, ctx)

        # --- x87 ---
        if m.startswith("f") and m not in ("fwait",):
            return self._lift_fpu(insn, ctx)

        # --- SSE ---
        if m.startswith(("mov", "add", "sub", "mul", "div", "xor", "and", "or",
                         "comis", "ucomis", "cvt", "sqrt", "min", "max", "r",
                         "shuf", "unpck", "pack", "pcm", "pxor", "pand", "por",
                         "psub", "padd", "pmul", "psll", "psrl", "psra")) and \
                any(op.reg and op.reg.startswith("xmm") for op in ops) or \
                m in ("movmskps", "movd", "movq"):
            return self._lift_sse(insn, ctx)

        if m in ("mov", "movabs"):
            return self._lift_mov(insn)
        if m in ("movzx", "movzb", "movzwl", "movzbl", "movzww"):
            return self._lift_movx(insn, signed=False)
        if m in ("movsx", "movsb", "movswl", "movsbl", "movsww", "movsxd"):
            return self._lift_movx(insn, signed=True)
        if m == "lea":
            if len(ops) < 2 or ops[1].type != "mem":
                return self._unsupported(insn, ctx)
            width = 2 if (ops[0].reg or "") in _REG16 else 4
            return self._write(ops[0], self._mem_addr(ops[1]), width)
        if m == "xchg":
            return self._lift_xchg(insn)
        if m in ("push", "pushal", "pushad", "pushfd", "pushf"):
            return self._lift_push(insn)
        if m in ("pop", "popal", "popad", "popfd", "popf"):
            return self._lift_pop(insn)
        if m in ("add", "adc", "sub", "sbb", "and", "or", "xor", "cmp", "test"):
            return self._lift_binop(insn)
        if m in ("inc", "dec"):
            return self._lift_incdec(insn)
        if m == "neg":
            return self._lift_neg(insn)
        if m == "not":
            return self._write(ops[0], f"~({self._read(ops[0])})")
        if m in ("imul", "mul"):
            return self._lift_mul(insn, signed=(m == "imul"))
        if m in ("div", "idiv"):
            return self._lift_div(insn, signed=(m == "idiv"))
        if m in ("shl", "sal", "shr", "sar", "rol", "ror", "rcl", "rcr",
                 "shld", "shrd"):
            return self._lift_shift(insn)
        if m in ("bt", "bts", "btr", "btc"):
            return self._lift_bt(insn)
        if m in ("bsf", "bsr"):
            return self._lift_bitscan(insn)
        if m == "bswap":
            return self._write(ops[0], f"sab_rc_bswap32({self._read(ops[0])})")
        if m == "cdq":
            return ["edx = (eax & 0x80000000u) ? 0xFFFFFFFFu : 0u;"]
        if m == "cwd":
            return ["SET_LO16(edx, (LO16(eax) & 0x8000u) ? 0xFFFFu : 0u);"]
        if m == "cwde":
            return ["eax = SX16(eax);"]
        if m in ("cbw",):
            return ["SET_LO16(eax, SX8(LO8(eax)));"]
        if m in ("aaa", "aas", "daa", "das", "aam", "aad"):
            return self._lift_bcd(insn)
        if m == "arpl":
            return self._lift_arpl(insn)
        if m in ("lds", "les", "lfs", "lgs", "lss"):
            return self._lift_load_far(insn)
        if m == "leave":
            return ["esp = ebp;", "ebp = sab_pop();", "sab_rc_ebp = ebp;"]
        if m == "enter":
            return self._lift_enter(insn)
        if m in ("call",):
            return self._lift_call(insn)
        if m in ("ret", "retn"):
            return self._lift_ret(insn, ctx)
        if m == "retf":
            return self._lift_retf(insn, ctx)
        if m == "jmp":
            return self._lift_jmp(insn, ctx)
        if m in ("jecxz", "jcxz", "loop", "loope", "loopne", "loopz", "loopnz"):
            return self._lift_loop(insn, ctx)
        if m.startswith("j") and m != "jmp":
            return self._lift_jcc(insn, ctx)
        if m.startswith("set"):
            return self._lift_setcc(insn)
        if m.startswith("cmov"):
            return self._lift_cmov(insn)
        if m == "lahf":
            return ["SET_HI8(eax, (uint8_t)((fl & 0xD5u) | 0x02u));"]
        if m == "sahf":
            return ["fl = (fl & ~0xD5u) | (HI8(eax) & 0xD5u);"]
        if m == "clc":
            return ["fl &= ~SAB_CF;"]
        if m == "stc":
            return ["fl |= SAB_CF;"]
        if m == "cmc":
            return ["fl ^= SAB_CF;"]
        if m == "cld":
            return ["fl &= ~SAB_DF;"]
        if m == "std":
            return ["fl |= SAB_DF;"]
        if m == "cli":
            return ["fl &= ~SAB_IF;"]
        if m == "sti":
            return ["fl |= SAB_IF;"]
        if m in ("xlat", "xlatb"):
            return ["SET_LO8(eax, MEM8(ebx + LO8(eax)));"]
        if m in ("in", "out", "insb", "insw", "insd", "outsb", "outsw", "outsd"):
            return self._lift_port_io(insn, ctx)
        if m in ("invd", "wbinvd"):
            return []
        if m == "bound":
            return self._unsupported(insn, ctx)
        if m == "int3":
            return [f'sab_unimplemented("int3 at 0x{insn.address:08X}");', "return;"]
        if m in ("int1", "int", "hlt", "ud2", "ud0", "lcall", "ljmp", "iret",
                 "iretd", "iretf"):
            return self._unsupported(insn, ctx, terminator=True)
        if m in ("salc",):
            return ["SET_LO8(eax, (fl & SAB_CF) ? 0xFFu : 0x00u);"]
        if m == "cmpxchg":
            return self._lift_cmpxchg(insn)
        if m == "xadd":
            return self._lift_xadd(insn)
        if m in ("rdtsc", "cpuid", "sysenter", "sysexit", "rdmsr", "wrmsr"):
            return self._unsupported(insn, ctx)

        return self._unsupported(insn, ctx)

    @staticmethod
    def _is_terminator(insn: Instruction) -> bool:
        m = insn.mnemonic
        return (
            m in ("ret", "retn", "retf", "lret", "jmp", "int3", "int1", "hlt",
                  "ud2", "ud0", "lcall", "ljmp", "iret", "iretd", "iretf")
            or m == "int"
            or m.startswith("j")
            or m in ("loop", "loope", "loopne", "loopz", "loopnz")
        )

    @staticmethod
    def _continues(insn: Instruction) -> bool:
        """True if execution can proceed to insn.end_address (not ret/jmp/...)."""
        m = insn.mnemonic
        return not (
            m in ("ret", "retn", "retf", "lret", "jmp", "ljmp", "lcall", "int3", "int1",
                  "hlt", "ud2", "ud0", "iret", "iretd", "iretf", "int")
        )

    def _fall_through(self, target: int, start: int, ctx: _Ctx) -> list[str]:
        if target in ctx.cfg.instructions:
            return [f"goto {self._label(target)};"]
        if target in self.emitted and target != start:
            return self._call_generated(target, tail=True)
        return [f'sab_unimplemented("fell off 0x{start:08X} into 0x{target:08X}");',
                "return;"]

    def _unsupported(self, insn: Instruction, ctx: _Ctx, terminator: bool = False) -> list[str]:
        message = f"{insn.mnemonic} {insn.op_str} at 0x{insn.address:08X}"
        key = insn.mnemonic
        self.unsupported_instructions[key] = self.unsupported_instructions.get(key, 0) + 1
        ctx.unsupported.append(message)
        lines = [f'sab_unimplemented("unsupported x86: {message}");']
        if terminator:
            lines.append("return;")
        return lines

    # ── data movement ──────────────────────────────────────────────────
    def _lift_mov(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return [f"/* mov {insn.op_str} */"]
        dst, src = ops[0], ops[1]
        if dst.type == "reg" and (dst.reg or "") in _SEGMENT:
            return [f"/* mov {(dst.reg or '').upper()}, {insn.op_str} ignored */"]
        if src.type == "reg" and (src.reg or "") in _SEGMENT:
            width = 2 if (dst.reg or "") in _REG16 else 4
            return self._write(dst, "0", width)
        width = self._op_width(dst)
        # A register source keeps its own width; x86 requires them to match
        # here, but `mov eax, al` does not exist and Capstone reports the
        # actual width consistently.
        return self._write(dst, self._read(src, width), width)

    def _lift_movx(self, insn: Instruction, signed: bool) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return []
        dst, src = ops[0], ops[1]
        src_width = self._op_width(src)
        if src_width == 4:
            src_width = 2
        expr = self._read(src, src_width)
        if signed:
            expr = f"SX{src_width * 8}({expr})"
            if src_width == 2:
                expr = f"SX16({expr})"
        else:
            expr = f"ZX{src_width * 8}({expr})"
            if src_width == 2:
                expr = f"ZX16({expr})"
        dst_width = self._op_width(dst)
        return self._write(dst, expr, dst_width)

    def _lift_xchg(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return []
        a, b = ops[0], ops[1]
        width = self._op_width(a)
        if a.type == "reg" and b.type == "reg" and a.reg == b.reg:
            return []
        return [
            "{",
            f"    uint32_t _x = {self._read(a, width)};",
            f"    uint32_t _y = {self._read(b, width)};",
        ] + ["    " + line for line in self._write(a, "_y", width)] + [
            "    " + line for line in self._write(b, "_x", width)
        ] + ["}"]

    def _lift_push(self, insn: Instruction) -> list[str]:
        m = insn.mnemonic
        if m in ("pushal", "pushad"):
            return [
                "{",
                "    uint32_t _sp = esp;",
                "    PUSH32(esp, eax); PUSH32(esp, ecx); PUSH32(esp, edx);",
                "    PUSH32(esp, ebx); PUSH32(esp, _sp); PUSH32(esp, ebp);",
                "    PUSH32(esp, esi); PUSH32(esp, edi);",
                "}",
            ]
        if m in ("pushfd", "pushf"):
            return ["PUSH32(esp, (fl | 0x202u));"]
        if not insn.operands:
            return []
        op = insn.operands[0]
        if op.type == "imm":
            raw = bytes.fromhex(insn.bytes_hex)
            opcode_index = 1 if raw[:1] == b"\x66" else 0
            if len(raw) > opcode_index and raw[opcode_index] == 0x6A:
                # push imm8 sign-extends to the operand size.
                value = f"(uint32_t)(int32_t)(int8_t)0x{(op.imm or 0) & 0xFF:02X}u"
                if 0x66 in insn.prefix:
                    return [f"sab_rc_push16({value});"]
                return [f"sab_push({value});"]
            width = 2 if 0x66 in insn.prefix else 4
            value = _imm(op.imm or 0, 16 if width == 2 else 32)
            if width == 2:
                return [f"sab_rc_push16({value});"]
            return [f"sab_push({value});"]
        width = self._op_width(op)
        if width == 2:
            return [f"sab_rc_push16({self._read(op, 2)});"]
        return [f"sab_push({self._read(op, 4)});"]

    def _lift_pop(self, insn: Instruction) -> list[str]:
        m = insn.mnemonic
        if m in ("popal", "popad"):
            return [
                "{",
                "    uint32_t _v;",
                "    edi = sab_pop(); esi = sab_pop(); _v = sab_pop();",
                "    sab_rc_ebp = _v; ebp = _v;",
                "    (void)sab_pop(); /* saved esp */",
                "    ebx = sab_pop(); edx = sab_pop(); ecx = sab_pop(); eax = sab_pop();",
                "}",
            ]
        if m in ("popfd", "popf"):
            return ["fl = (sab_pop() & ~0x0002u) | 0x0002u;"]
        if not insn.operands:
            return []
        op = insn.operands[0]
        if op.type == "reg" and (op.reg or "").lower() in _SEGMENT:
            # POP Sreg still consumes a slot even though the selector is not
            # part of the flat guest model.
            if 0x66 in insn.prefix:
                return ["(void)sab_rc_pop16();"]
            return ["(void)sab_pop();"]
        width = self._op_width(op)
        if op.type == "reg":
            if width == 2:
                return self._write_reg(op.reg or "", "sab_rc_pop16()", 2)
            if (op.reg or "") == "esp":
                return ["esp = sab_pop();"]
            if (op.reg or "") == "ebp":
                return ["ebp = sab_pop();", "sab_rc_ebp = ebp;"]
            return [f"{self._read_reg(op.reg or '', 4)} = sab_pop();"]
        if op.type == "mem":
            if width == 2:
                return [
                    "{",
                    "    uint32_t _v = sab_rc_pop16();",
                    f"    MEM16({self._mem_addr(op)}) = (uint16_t)_v;",
                    "}",
                ]
            return [
                "{",
                "    uint32_t _v = sab_pop();",
                f"    MEM32({self._mem_addr(op)}) = _v;",
                "}",
            ]
        return []

    # ── ALU ─────────────────────────────────────────────────────────────
    def _helper_name(self, mne: str, width: int) -> str:
        return f"sab_rc_{mne}{width * 8}"

    def _lift_binop(self, insn: Instruction) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        if len(ops) < 2:
            return [f"/* {m} {insn.op_str} */"]
        dst, src = ops[0], ops[1]
        width = self._op_width(dst)
        if width not in (1, 2, 4):
            return [f"/* {m} {insn.op_str}: unsupported width */"]
        a = self._read(dst, width)
        b = self._read(src, width)
        if m == "test":
            return [f"sab_rc_test{width * 8}({a}, {b}, &fl);"]
        helper = self._helper_name(m, width)
        if m == "cmp":
            return [f"sab_rc_cmp{width * 8}({a}, {b}, &fl);"]
        return self._write(dst, f"{helper}({a}, {b}, &fl)", width)

    def _lift_incdec(self, insn: Instruction) -> list[str]:
        if not insn.operands:
            return []
        op = insn.operands[0]
        width = self._op_width(op)
        helper = self._helper_name(insn.mnemonic, width)
        return self._write(op, f"{helper}({self._read(op, width)}, &fl)", width)

    def _lift_neg(self, insn: Instruction) -> list[str]:
        op = insn.operands[0]
        width = self._op_width(op)
        return self._write(op, f"sab_rc_neg{width * 8}({self._read(op, width)}, &fl)", width)

    # ── multiply / divide ───────────────────────────────────────────────
    def _lift_mul(self, insn: Instruction, *, signed: bool) -> list[str]:
        ops = insn.operands
        if not ops:
            return []
        if len(ops) == 1:
            width = self._op_width(ops[0])
            src = self._read(ops[0])
            helper = f"sab_rc_{'i' if signed else 'u'}mul{width * 8}"
            if width == 1:
                return [
                    "{",
                    f"    uint32_t _hi; uint32_t _lo = {helper}(LO8(eax), {src}, &_hi, &fl);",
                    "    SET_LO16(eax, _lo | (_hi << 8));",
                    "}",
                ]
            if width == 2:
                return [
                    "{",
                    f"    uint32_t _hi; uint32_t _lo = {helper}(LO16(eax), {src}, &_hi, &fl);",
                    "    SET_LO16(eax, _lo); SET_LO16(edx, _hi);",
                    "}",
                ]
            return [
                "{",
                f"    uint32_t _hi; eax = {helper}(eax, {src}, &_hi, &fl);",
                "    edx = _hi;",
                "}",
            ]
        # Two/three operand IMUL: dst = src1 * src2.
        if len(ops) == 2:
            dst, src = ops[0], ops[1]
            if not signed:
                return [f"/* mul {insn.op_str} */"]
            width = self._op_width(dst)
            helper = f"sab_rc_imul{width * 8}"
            a = self._read(dst, width)
            b = self._read(src, width)
            return [
                "{",
                f"    uint32_t _hi; uint32_t _r = {helper}({a}, {b}, &_hi, &fl);",
            ] + ["    " + line for line in self._write(dst, "_r", width)] + ["}"]
        if len(ops) >= 3:
            if not signed:
                return []
            dst, src, imm = ops[0], ops[1], ops[2]
            width = self._op_width(dst)
            helper = f"sab_rc_imul{width * 8}"
            a = self._read(src, width)
            b = _imm(imm.imm or 0, width * 8)
            return [
                "{",
                f"    uint32_t _hi; uint32_t _r = {helper}({a}, {b}, &_hi, &fl);",
            ] + ["    " + line for line in self._write(dst, "_r", width)] + ["}"]
        return []

    def _lift_div(self, insn: Instruction, *, signed: bool) -> list[str]:
        if not insn.operands:
            return []
        op = insn.operands[0]
        width = self._op_width(op)
        divisor = self._read(op, width)
        tag = insn.address
        if width == 4:
            fn = "sab_rc_idiv32" if signed else "sab_rc_udiv32"
            return [
                "{",
                f"    uint32_t _q, _r; int _e = {fn}(edx, eax, {divisor}, &_q, &_r);",
                f'    if (_e) {{ sab_unimplemented("divide error at 0x{tag:08X}"); eax = 0; edx = 0; }}',
                "    else { eax = _q; edx = _r; }",
                "}",
            ]
        if width == 2:
            return [
                "{",
                f"    uint32_t _m = {divisor} & 0xFFFFu;",
                f'    if (_m == 0u) {{ sab_unimplemented("divide error at 0x{tag:08X}"); eax = 0; edx = 0; }}',
                "    else {",
                "        uint32_t _n = (LO16(edx) << 16) | LO16(eax);",
                "        uint32_t _q = _n / _m, _r = _n % _m;",
                "        if (_q > 0xFFFFu) { eax = 0; edx = 0; }",
                "        else { SET_LO16(eax, _q); SET_LO16(edx, _r); }",
                "    }",
                "}",
            ] if not signed else [
                "{",
                f"    int32_t _m = (int16_t)({divisor});",
                f'    if (_m == 0) {{ sab_unimplemented("divide error at 0x{tag:08X}"); eax = 0; edx = 0; }}',
                "    else {",
                "        int32_t _n = (int32_t)((LO16(edx) << 16) | LO16(eax));",
                "        int32_t _q = _n / _m, _r = _n % _m;",
                "        if (_q < -32768 || _q > 32767) { eax = 0; edx = 0; }",
                "        else { SET_LO16(eax, (uint32_t)_q); SET_LO16(edx, (uint32_t)_r); }",
                "    }",
                "}",
            ]
        if width == 1:
            return [
                "{",
                f"    uint32_t _m = {divisor} & 0xFFu;",
                f'    if (_m == 0u) {{ sab_unimplemented("divide error at 0x{tag:08X}"); eax = 0; }}',
                "    else {",
                "        uint32_t _n = LO16(eax);",
                "        uint32_t _q = _n / _m, _r = _n % _m;",
                "        if (_q > 0xFFu) { eax = 0; }",
                "        else SET_LO16(eax, _q | (_r << 8));",
                "    }",
                "}",
            ] if not signed else [
                "{",
                f"    int32_t _m = (int8_t)({divisor});",
                f'    if (_m == 0) {{ sab_unimplemented("divide error at 0x{tag:08X}"); eax = 0; }}',
                "    else {",
                "        int32_t _n = (int16_t)LO16(eax);",
                "        int32_t _q = _n / _m, _r = _n % _m;",
                "        if (_q < -128 || _q > 127) { eax = 0; }",
                "        else SET_LO16(eax, ((uint32_t)_q & 0xFFu) | (((uint32_t)_r & 0xFFu) << 8));",
                "    }",
                "}",
            ]
        return []

    # ── shifts / rotates ────────────────────────────────────────────────
    def _count_expr(self, op: Operand, width: int) -> str:
        if op.type == "imm":
            return _imm(op.imm or 0, 8)
        if op.type == "reg" and (op.reg or "") == "cl":
            return "LO8(ecx)"
        return self._read(op, 1)

    def _lift_shift(self, insn: Instruction) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        if len(ops) < 2:
            return [f"/* {m} {insn.op_str} */"]
        dst = ops[0]
        width = self._op_width(dst)
        a = self._read(dst, width)
        count = self._count_expr(ops[1], width)
        if m in ("shld", "shrd"):
            if len(ops) < 3:
                return []
            src = self._read(ops[1], width)
            count = self._count_expr(ops[2], width)
            fn = "sab_rc_shld" if m == "shld" else "sab_rc_shrd"
            expr = f"{fn}({a}, {src}, {count}, {width * 8}, &fl)"
        else:
            fn = {
                "shl": "sab_rc_shl", "sal": "sab_rc_shl",
                "shr": "sab_rc_shr", "sar": "sab_rc_sar",
                "rol": "sab_rc_rol", "ror": "sab_rc_ror",
                "rcl": "sab_rc_rcl", "rcr": "sab_rc_rcr",
            }[m]
            expr = f"{fn}({a}, {count}, {width * 8}, &fl)"
        return self._write(dst, expr, width)

    # ── bit operations ──────────────────────────────────────────────────
    def _lift_bt(self, insn: Instruction) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        if len(ops) < 2:
            return []
        dst, src = ops[0], ops[1]
        width = self._op_width(dst)
        bits = width * 8
        if dst.type == "reg":
            if src.type == "imm":
                bit = (src.imm or 0) & (bits - 1)
            else:
                bit = f"({self._read(src, width)} & {bits - 1}u)"
            a = self._read(dst, width)
        else:
            # Bit string addressing: the effective address advances by one
            # operand for every `bits` index.  Compute the byte/word/dword
            # offset in a temp.
            index = self._read(src, 4) if src.type != "imm" else _imm(src.imm or 0, 32)
            return self._lift_bt_mem(insn, dst, index, width)
        if m == "bt":
            return [
                f"fl = (fl & ~SAB_CF) | ((sab_rc_bt_bit({a}, {bit}) ? SAB_CF : 0u));"
            ]
        old = f"sab_rc_bt_bit({a}, {bit})"
        if m == "bts":
            new = f"({a} | (1u << (({bit}) & 31u)))"
        elif m == "btr":
            new = f"({a} & ~(1u << (({bit}) & 31u)))"
        else:
            new = f"({a} ^ (1u << (({bit}) & 31u)))"
        return [
            "{",
            f"    uint32_t _bit = {bit};",
            f"    uint32_t _old = {a} & (1u << (_bit & 31u));",
            f"    fl = (fl & ~SAB_CF) | (_old ? SAB_CF : 0u);",
        ] + ["    " + line for line in self._write(dst, new, width)] + ["}"]

    def _lift_bt_mem(self, insn: Instruction, dst: Operand, index: str, width: int) -> list[str]:
        m = insn.mnemonic
        unit = width * 8
        addr = self._mem_addr(dst)
        size = width
        if m == "bt":
            return [
                "{",
                f"    uint32_t _idx = {index};",
                f"    uint32_t _a = {addr} + (_idx / {unit}u) * {size}u;",
                f"    uint32_t _v = MEM{unit}(_a);",
                f"    fl = (fl & ~SAB_CF) | ((_v >> (_idx & {unit - 1}u)) & SAB_CF);",
                "}",
            ]
        return [
            "{",
            f"    uint32_t _idx = {index};",
            f"    uint32_t _a = {addr} + (_idx / {unit}u) * {size}u;",
            f"    MEM{unit}(_a) = (uint{unit}_t)sab_rc_bt_modify(MEM{unit}(_a), _idx & {unit - 1}u, { {'bts': 1, 'btr': 2, 'btc': 3}[m] }u, &fl);",
            "}",
        ]

    def _lift_bitscan(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return []
        dst, src = ops[0], ops[1]
        width = self._op_width(dst)
        fn = "sab_rc_bsf" if insn.mnemonic == "bsf" else "sab_rc_bsr"
        return self._write(dst, f"{fn}({self._read(src, width)}, {width * 8}, &fl)", width)

    # ── BCD / far pointers / misc ───────────────────────────────────────
    def _lift_bcd(self, insn: Instruction) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        if m in ("aam", "aad"):
            base = "10"
            if ops and ops[0].type == "imm":
                base = _imm(ops[0].imm or 0, 8)
            return [f"sab_rc_{m}(&eax, {base}, &fl);"]
        return [f"sab_rc_{m}(&eax, &fl);"]

    def _lift_arpl(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return []
        dst, src = ops[0], ops[1]
        return [
            "{",
            f"    uint32_t _d = {self._read(dst, 2)};",
            f"    uint32_t _s = {self._read(src, 2)};",
            "    if ((_d & 3u) < (_s & 3u)) { fl |= SAB_ZF; _d = (_d & ~3u) | (_s & 3u); }",
            "    else fl &= ~SAB_ZF;",
        ] + ["    " + line for line in self._write(dst, "_d", 2)] + ["}"]

    def _lift_load_far(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2 or ops[1].type != "mem":
            return []
        dst = ops[0]
        width = 4 if (dst.reg or "") in _REG32 else 2
        return self._write(dst, f"MEM{width * 8}({self._mem_addr(ops[1])})", width)

    def _lift_enter(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 1:
            return []
        size = ops[0].imm or 0
        level = ops[1].imm if len(ops) > 1 else 0
        if level:
            return [f'sab_unimplemented("ENTER level {level} at 0x{insn.address:08X}");']
        return [
            "PUSH32(esp, ebp);",
            "ebp = esp; sab_rc_ebp = ebp;",
            f"esp -= {size}u;",
        ]

    def _lift_port_io(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        ctx.warnings.append(f"port I/O at 0x{insn.address:08X}: {insn.mnemonic} {insn.op_str}")
        ops = insn.operands
        if insn.mnemonic == "in" and ops and ops[0].type == "reg":
            width = self._op_width(ops[0])
            return self._write(ops[0], "0", width)
        return ["/* port I/O ignored */"]

    def _lift_cmpxchg(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return [f"/* {insn.mnemonic} {insn.op_str} */"]
        dst, src = ops[0], ops[1]
        width = self._op_width(dst)
        read_acc = {1: "LO8(eax)", 2: "LO16(eax)", 4: "eax"}[width]
        write_acc = {1: "SET_LO8(eax, _d)", 2: "SET_LO16(eax, _d)", 4: "eax = _d"}[width]
        return [
            "{",
            f"    uint32_t _d = {self._read(dst, width)};",
            f"    sab_rc_cmp{width * 8}({read_acc}, _d, &fl);",
            "    if (fl & SAB_ZF) {",
        ] + ["        " + line for line in self._write(dst, self._read(src, width), width)] + [
            "    } else {",
            f"        {write_acc};",
            "    }",
            "}",
        ]

    def _lift_xadd(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return []
        dst, src = ops[0], ops[1]
        width = self._op_width(dst)
        return [
            "{",
            f"    uint32_t _old = {self._read(dst, width)};",
            f"    uint32_t _new = sab_rc_add{width * 8}(_old, {self._read(src, width)}, &fl);",
        ] + ["    " + line for line in self._write(dst, "_new", width)] + [
            "    " + line for line in self._write(src, "_old", width)
        ] + ["}"]

    # ── control flow ────────────────────────────────────────────────────
    def _label(self, address: int) -> str:
        return f"loc_{address:08X}"

    def _call_generated(self, target: int, *, tail: bool) -> list[str]:
        lines = ["sab_rc_ebp = ebp;"]
        if target in self.seh_helpers:
            lines.append("g_seh_ebp = ebp;")
        lines.append(f"sub_{target:08X}();")
        if target in self.seh_helpers:
            lines.append("ebp = g_seh_ebp;")
        if tail:
            lines.append("return;")
        return lines

    def _call_via_dispatch(self, target_expr: str) -> list[str]:
        return [f"sab_icall({target_expr});"]

    def _lift_call(self, insn: Instruction) -> list[str]:
        ret_va = insn.address + insn.size
        if insn.call_target is not None:
            target = insn.call_target
            if target in self.emitted:
                return (
                    ["sab_rc_ebp = ebp;"]
                    + (["g_seh_ebp = ebp;"] if target in self.seh_helpers else [])
                    + [f"PUSH32(esp, 0x{ret_va:08X}u);", f"sub_{target:08X}();"]
                    + (["ebp = g_seh_ebp;"] if target in self.seh_helpers else [])
                )
            return [
                "sab_rc_ebp = ebp;",
                f"PUSH32(esp, 0x{ret_va:08X}u);",
                f"sab_icall(0x{target:08X}u);",
            ]
        if not insn.operands:
            return [f'/* call with no operand at 0x{insn.address:08X} */']
        target_expr = self._read(insn.operands[0])
        return [
            "sab_rc_ebp = ebp;",
            "{",
            f"    uint32_t _target = {target_expr};",
            f"    PUSH32(esp, 0x{ret_va:08X}u);",
            "    sab_icall(_target);",
            "}",
        ]

    def _lift_ret(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        extra = 0
        if insn.operands and insn.operands[0].type == "imm":
            extra = insn.operands[0].imm or 0
        prefix = []
        if ctx.cfg.start in self.seh_helpers:
            prefix.append("g_seh_ebp = ebp;")
        return prefix + [f"esp += {4 + extra}u; return;"]

    def _lift_retf(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        # Far return pops EIP and CS.  This image has none in reachable code;
        # keep the stack arithmetic explicit anyway.
        extra = 0
        if insn.operands and insn.operands[0].type == "imm":
            extra = insn.operands[0].imm or 0
        ctx.warnings.append(f"far return at 0x{insn.address:08X}")
        return [f"esp += {8 + extra}u; return;"]

    def _lift_jmp(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        target = insn.jump_target
        if target is not None:
            if target in ctx.cfg.instructions:
                return [f"goto {self._label(target)};"]
            if target in self.emitted and target != ctx.cfg.start:
                return self._call_generated(target, tail=True)
            return [
                f'sab_unimplemented("jmp to 0x{target:08X} from 0x{insn.address:08X}");',
                "return;",
            ]
        if not insn.operands:
            return []
        expr = self._read(insn.operands[0])
        lines = [
            "sab_rc_ebp = ebp;",
            "{",
            f"    uint32_t _target = {expr};",
        ]
        # If this function has local labels, an indexed jump may select one
        # directly (MSVC uses a register for a continuation chain as well as
        # for switch tables).
        local = [a for a in ctx.cfg.leaders if a in ctx.cfg.instructions]
        for address in sorted(local):
            lines.append(f"    if (_target == 0x{address:08X}u) goto {self._label(address)};")
        lines += [
            "    sab_icall(_target);",
            "    return;",
            "}",
        ]
        return lines

    def _lift_jcc(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        target = insn.jump_target
        cond = self._cond(insn.mnemonic)
        if cond is None:
            return [f'/* branch {insn.mnemonic} {insn.op_str}: unsupported condition */']
        if target is None:
            return []
        if target in ctx.cfg.instructions:
            return [f"if ({cond}) goto {self._label(target)};"]
        if target in self.emitted and target != ctx.cfg.start:
            return [
                f"if ({cond}) {{",
            ] + ["    " + line for line in self._call_generated(target, tail=True)] + ["}"]
        return [
            f'if ({cond}) {{ sab_unimplemented("branch to 0x{target:08X} from 0x{insn.address:08X}"); return; }}'
        ]

    def _lift_loop(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        m = insn.mnemonic
        target = insn.jump_target
        if target is None:
            return []
        body = []
        if m in ("jecxz", "jcxz"):
            cond = "ecx == 0" if m == "jecxz" else "LO16(ecx) == 0"
            body.append(f"if ({cond}) goto {self._label(target)};")
        else:
            body.append("ecx -= 1;")
            if m == "loop":
                body.append(f"if (ecx != 0) goto {self._label(target)};")
            elif m in ("loope", "loopz"):
                body.append(f"if (ecx != 0 && (fl & SAB_ZF)) goto {self._label(target)};")
            else:
                body.append(f"if (ecx != 0 && !(fl & SAB_ZF)) goto {self._label(target)};")
        if target not in ctx.cfg.instructions:
            return [
                f'/* loop target 0x{target:08X} outside body; treating as fallthrough */'
            ]
        return body

    def _lift_setcc(self, insn: Instruction) -> list[str]:
        if not insn.operands:
            return []
        cond = self._cond(insn.mnemonic)
        if cond is None:
            return [f"/* {insn.mnemonic} {insn.op_str}: unsupported condition */"]
        return self._write(insn.operands[0], f"({cond}) ? 1u : 0u", 1)

    def _lift_cmov(self, insn: Instruction) -> list[str]:
        ops = insn.operands
        if len(ops) < 2:
            return []
        cond = self._cond(insn.mnemonic)
        if cond is None:
            return [f"/* {insn.mnemonic} {insn.op_str}: unsupported condition */"]
        width = self._op_width(ops[0])
        return [
            f"if ({cond}) {{",
        ] + ["    " + line for line in self._write(ops[0], self._read(ops[1], width), width)] + [
            "}"
        ]

    # ── string instructions ─────────────────────────────────────────────
    def _string_kind(self, insn: Instruction) -> Optional[tuple[str, str, int]]:
        m = insn.mnemonic.lower()
        repeat = None
        if m.startswith("rep "):
            repeat, m = "rep", m[4:].strip()
        elif m.startswith("repe "):
            repeat, m = "repe", m[5:].strip()
        elif m.startswith("repne "):
            repeat, m = "repne", m[6:].strip()
        elif m.startswith("repz "):
            repeat, m = "repe", m[5:].strip()
        elif m.startswith("repnz "):
            repeat, m = "repne", m[6:].strip()
        table = {
            "movsb": ("movs", 1), "movsw": ("movs", 2), "movsd": ("movs", 4),
            "stosb": ("stos", 1), "stosw": ("stos", 2), "stosd": ("stos", 4),
            "lodsb": ("lods", 1), "lodsw": ("lods", 2), "lodsd": ("lods", 4),
            "scasb": ("scas", 1), "scasw": ("scas", 2), "scasd": ("scas", 4),
            "cmpsb": ("cmps", 1), "cmpsw": ("cmps", 2), "cmpsd": ("cmps", 4),
        }
        if m in table:
            kind, size = table[m]
            # `movsd`/`cmpsd` with XMM operands are scalar SSE instructions;
            # Capstone also reports the implicit es:[edi]/[esi] operands of the
            # string forms, which must not be mistaken for SSE.
            if any(op.type == "reg" and (op.reg or "").startswith(("xmm", "mm"))
                   for op in insn.operands):
                return None
            return (repeat or "single", kind, size)
        return None

    def _lift_string(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        repeat, kind, size = self._string_kind(insn)  # type: ignore[misc]
        step = f"((fl & SAB_DF) ? -{size} : {size})"
        mem = f"MEM{size * 8}"
        reg = {1: "LO8(eax)", 2: "LO16(eax)", 4: "eax"}[size]
        lines: list[str] = []
        if repeat == "single":
            if kind == "movs":
                lines += [f"{mem}(edi) = {mem}(esi);", f"esi += {step};", f"edi += {step};"]
            elif kind == "stos":
                lines += [f"{mem}(edi) = {reg};", f"edi += {step};"]
            elif kind == "lods":
                lines += [f"{'SET_LO8(eax, ' + mem + '(esi))' if size == 1 else 'SET_LO16(eax, ' + mem + '(esi))' if size == 2 else 'eax = ' + mem + '(esi)'};", f"esi += {step};"]
            elif kind == "scas":
                lines += [
                    f"sab_rc_cmp{size * 8}({reg}, {mem}(edi), &fl);",
                    f"edi += {step};",
                ]
            else:
                lines += [
                    f"sab_rc_cmp{size * 8}({mem}(esi), {mem}(edi), &fl);",
                    f"esi += {step};",
                    f"edi += {step};",
                ]
            return lines

        # Repeat forms.  CMPS/SCAS update flags each iteration and stop on
        # ZF; the count is decremented after the operation, as on hardware.
        lines.append(f"while (ecx != 0u) {{")
        if kind == "movs":
            lines.append(f"    {mem}(edi) = {mem}(esi);")
            lines.append(f"    esi += {step}; edi += {step};")
        elif kind == "stos":
            lines.append(f"    {mem}(edi) = {reg};")
            lines.append(f"    edi += {step};")
        elif kind == "lods":
            if size == 1:
                lines.append(f"    SET_LO8(eax, {mem}(esi));")
            elif size == 2:
                lines.append(f"    SET_LO16(eax, {mem}(esi));")
            else:
                lines.append(f"    eax = {mem}(esi);")
            lines.append(f"    esi += {step};")
        elif kind == "scas":
            lines.append(f"    sab_rc_cmp{size * 8}({reg}, {mem}(edi), &fl);")
            lines.append(f"    edi += {step};")
        else:  # cmps
            lines.append(f"    sab_rc_cmp{size * 8}({mem}(esi), {mem}(edi), &fl);")
            lines.append(f"    esi += {step}; edi += {step};")
        lines.append("    ecx -= 1u;")
        if repeat == "repe" and kind in ("cmps", "scas"):
            lines.append("    if (!(fl & SAB_ZF)) break;")
        elif repeat == "repne" and kind in ("cmps", "scas"):
            lines.append("    if (fl & SAB_ZF) break;")
        lines.append("}")
        return lines

    # ── x87 ─────────────────────────────────────────────────────────────
    def _fpu_mem_value(self, op: Operand, integer: bool = False) -> str:
        size = op.mem_size or 4
        addr = self._mem_addr(op)
        if integer:
            if size == 2:
                return f"((long double)(int16_t)MEM16({addr}))"
            if size == 4:
                return f"((long double)(int32_t)MEM32({addr}))"
            return f"((long double)(int64_t)MEM64({addr}))"
        if size == 4:
            return f"((long double)MEMF({addr}))"
        if size == 8:
            return f"((long double)MEMD({addr}))"
        return f"MEM80({addr})"

    def _fpu_rhs(self, ops: list[Operand]) -> str:
        if not ops:
            return self._fp(1)
        op = ops[0]
        if op.type == "mem":
            return self._fpu_mem_value(op)
        if op.type == "reg":
            return self._fp(self._st_index(op.reg or "st(0)"))
        return self._fp(1)

    def _lift_fpu(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        if m == "fld":
            if not ops:
                return []
            op = ops[0]
            if op.type == "mem":
                return [f"sab_rc_fp_push({self._fpu_mem_value(op)});"]
            if op.type == "reg":
                index = self._st_index(op.reg or "st(0)")
                return [
                    "{",
                    f"    long double _v = {self._fp(index)};",
                    "    sab_rc_fp_push(_v);",
                    "}",
                ]
            return []
        if m in ("fst", "fstp"):
            pop = "sab_rc_fp_pop();" if m == "fstp" else ""
            if not ops:
                return [pop] if pop else []
            op = ops[0]
            if op.type == "mem":
                size = op.mem_size or 4
                addr = self._mem_addr(op)
                if size == 4:
                    line = f"sab_rc_wr_f32({addr}, sab_rc_fp_store32({self._fp(0)}));"
                elif size == 8:
                    line = f"sab_rc_wr_f64({addr}, sab_rc_fp_store64({self._fp(0)}));"
                else:
                    line = f"sab_rc_wr_f80({addr}, {self._fp(0)});"
                return ([line] + ([pop] if pop else []))
            if op.type == "reg":
                index = self._st_index(op.reg or "st(0)")
                if index == 0:
                    return [pop] if pop else []
                return [f"{self._fp(index)} = {self._fp(0)};"] + ([pop] if pop else [])
            return []
        if m == "fild":
            if not ops:
                return []
            return [f"sab_rc_fp_push({self._fpu_mem_value(ops[0], integer=True)});"]
        if m in ("fist", "fistp"):
            if not ops:
                return []
            op = ops[0]
            size = op.mem_size or 4
            addr = self._mem_addr(op)
            bits = size * 8
            pop = ["sab_rc_fp_pop();"] if m == "fistp" else []
            if size == 2:
                return [f"MEM16({addr}) = (uint16_t)sab_rc_fp_to_int({self._fp(0)}, {bits});"] + pop
            if size == 4:
                return [f"MEM32({addr}) = (uint32_t)sab_rc_fp_to_int({self._fp(0)}, {bits});"] + pop
            return [f"sab_rc_wr64({addr}, (uint64_t)sab_rc_fp_to_int({self._fp(0)}, {bits}));"] + pop
        if m in ("fadd", "faddp", "fmul", "fmulp", "fsub", "fsubp", "fsubr",
                 "fsubrp", "fdiv", "fdivp", "fdivr", "fdivrp",
                 "fiadd", "fimul", "fisub", "fisubr", "fidiv", "fidivr"):
            return self._fpu_arith(insn, ctx)
        if m in ("fcom", "fcomp", "fcompp", "fucom", "fucomp", "fucompp",
                 "ficom", "ficomp"):
            pops = 2 if m.endswith("pp") else (1 if m.endswith("p") else 0)
            rhs = self._fpu_rhs(ops)
            if m in ("ficom", "ficomp") and ops and ops[0].type == "mem":
                rhs = self._fpu_mem_value(ops[0], integer=True)
            return [f"sab_rc_fp_compare({self._fp(0)}, {rhs});"] + ["sab_rc_fp_pop();"] * pops
        if m in ("fcomi", "fcomip", "fucomi", "fucomip", "fucompi", "fcompi"):
            pops = 1 if m.endswith(("ip", "pi")) else 0
            rhs = self._fpu_rhs(ops)
            return [
                "{",
                f"    int _c = sab_rc_fp_compare({self._fp(0)}, {rhs});",
                "    sab_rc_fp_set_flags(&fl, _c);",
                "}" + (" sab_rc_fp_pop();" if pops else ""),
            ]
        if m == "ftst":
            return [f"sab_rc_fp_compare({self._fp(0)}, 0.0L);"]
        if m == "fxam":
            return [
                f"sab_rc_fp_sw = (uint16_t)((sab_rc_fp_sw & ~0x4700u) | sab_rc_fp_xam({self._fp(0)}));"
            ]
        if m == "fchs":
            return [f"{self._fp(0)} = -{self._fp(0)};"]
        if m == "fabs":
            return [f"{self._fp(0)} = fabsl({self._fp(0)});"]
        if m == "fsqrt":
            return [f"{self._fp(0)} = sab_rc_fp_pc(sqrtl({self._fp(0)}));"]
        if m == "fsin":
            return [f"{self._fp(0)} = sinl({self._fp(0)});"]
        if m == "fcos":
            return [f"{self._fp(0)} = cosl({self._fp(0)});"]
        if m == "fsincos":
            return [
                "{",
                f"    long double _a = {self._fp(0)};",
                f"    {self._fp(0)} = sinl(_a);",
                "    sab_rc_fp_push(cosl(_a));",
                "}",
            ]
        if m == "fptan":
            return [
                "{",
                f"    {self._fp(0)} = tanl({self._fp(0)});",
                "    sab_rc_fp_push(1.0L);",
                "}",
            ]
        if m == "fpatan":
            return [
                "{",
                f"    long double _x = {self._fp(0)};",
                f"    {self._fp(1)} = atan2l({self._fp(1)}, _x);",
                "    sab_rc_fp_pop();",
                "}",
            ]
        if m == "fyl2x":
            return [
                "{",
                f"    long double _x = {self._fp(0)};",
                f"    {self._fp(1)} = {self._fp(1)} * log2l(_x);",
                "    sab_rc_fp_pop();",
                "}",
            ]
        if m == "fyl2xp1":
            return [
                "{",
                f"    long double _x = {self._fp(0)};",
                f"    {self._fp(1)} = {self._fp(1)} * log2l(_x + 1.0L);",
                "    sab_rc_fp_pop();",
                "}",
            ]
        if m == "f2xm1":
            return [f"{self._fp(0)} = exp2l({self._fp(0)}) - 1.0L;"]
        if m in ("fprem", "fprem1"):
            fn = "fmodl" if m == "fprem" else "remainderl"
            return [
                f"{self._fp(0)} = {fn}({self._fp(0)}, {self._fp(1)});",
                "sab_rc_fp_sw &= (uint16_t)~0x0400u; /* C2: quotient complete */",
            ]
        if m == "fscale":
            return [f"{self._fp(0)} = ldexpl({self._fp(0)}, (int){self._fp(1)});"]
        if m == "frndint":
            return [f"{self._fp(0)} = sab_rc_fp_round({self._fp(0)});"]
        if m == "fxch":
            index = 1
            if ops:
                for op in reversed(ops):
                    if op.type == "reg" and (op.reg or "").startswith("st"):
                        index = self._st_index(op.reg or "st(1)")
                        break
            if index == 0:
                return []
            return [
                "{",
                f"    long double _t = {self._fp(0)};",
                f"    {self._fp(0)} = {self._fp(index)};",
                f"    {self._fp(index)} = _t;",
                "}",
            ]
        if m == "fld1":
            return ["sab_rc_fp_push(1.0L);"]
        if m == "fldz":
            return ["sab_rc_fp_push(0.0L);"]
        if m == "fldpi":
            return ["sab_rc_fp_push(3.14159265358979323846264338327950288L);"]
        if m == "fldl2e":
            return ["sab_rc_fp_push(1.44269504088896340735992468100189214L);"]
        if m == "fldl2t":
            return ["sab_rc_fp_push(3.32192809488736234787031942948939018L);"]
        if m == "fldlg2":
            return ["sab_rc_fp_push(0.301029995663981195213738894724493027L);"]
        if m == "fldln2":
            return ["sab_rc_fp_push(0.693147180559945309417232121458176568L);"]
        if m in ("fnstsw", "fstsw"):
            status = "sab_rc_fp_status()"
            if ops:
                op = ops[0]
                if op.type == "reg" and (op.reg or "") in ("ax", "eax"):
                    return [f"eax = (eax & 0xFFFF0000u) | (uint32_t){status};"]
                if op.type == "mem":
                    return [f"MEM16({self._mem_addr(op)}) = {status};"]
            return [f"eax = (eax & 0xFFFF0000u) | (uint32_t){status};"]
        if m == "fnstcw":
            if ops and ops[0].type == "mem":
                return [f"MEM16({self._mem_addr(ops[0])}) = sab_rc_fp_cw;"]
            return []
        if m == "fldcw":
            if ops and ops[0].type == "mem":
                return [f"sab_rc_fp_cw = MEM16({self._mem_addr(ops[0])});"]
            return []
        if m in ("fnclex", "fclex"):
            return ["sab_rc_fp_sw &= (uint16_t)~0x003Fu;"]
        if m in ("finit", "fninit"):
            return [
                "sab_rc_fp_cw = 0x037Fu;",
                "sab_rc_fp_sw = 0;",
                "sab_rc_fp_top = 0;",
            ]
        if m in ("fldenv", "fnstenv", "fstenv", "fnsave", "fsave", "frstor"):
            if not ops or ops[0].type != "mem":
                return []
            addr = self._mem_addr(ops[0])
            if m in ("fnstenv", "fstenv"):
                return [f"sab_rc_fp_save_env({addr}, 0);"]
            if m in ("fnsave", "fsave"):
                return [
                    f"sab_rc_fp_save_env({addr}, 1);",
                    "sab_rc_fp_cw = 0x037Fu; sab_rc_fp_sw = 0; sab_rc_fp_top = 0;",
                ]
            if m == "fldenv":
                return [f"sab_rc_fp_restore_env({addr}, 0);"]
            return [
                f"sab_rc_fp_restore_env({addr}, 1);",
                "sab_rc_fp_top = (sab_rc_fp_sw >> 11) & 7;",
            ]
        if m in ("ffree", "ffreep", "fnop", "fincstp", "fdecstp"):
            if m == "fincstp":
                return ["sab_rc_fp_top = (sab_rc_fp_top + 1) & 7;"]
            if m == "fdecstp":
                return ["sab_rc_fp_top = (sab_rc_fp_top - 1) & 7;"]
            return []
        if m.startswith("fcmov"):
            cond = self._cond(m[1:])
            if cond is None or not ops:
                return []
            index = self._st_index(ops[-1].reg or "st(0)")
            return [f"if ({cond}) {self._fp(0)} = {self._fp(index)};"]
        return self._unsupported(insn, ctx)

    def _fpu_arith(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        integer = m.startswith("fi")
        base = m[:-1] if m.endswith("p") else m
        if integer:
            base = "f" + base[2:]
        reverse = base.endswith("r")
        core = base[:-1] if reverse else base
        op = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}[core]
        pops = m.endswith("p")

        def combine(dst: str, src: str) -> str:
            if reverse and core in ("fsub", "fdiv"):
                return f"{dst} = sab_rc_fp_pc(({src}) {op} ({dst}));"
            return f"{dst} = sab_rc_fp_pc(({dst}) {op} ({src}));"

        if not ops:
            return [combine(self._fp(1), self._fp(0)), "sab_rc_fp_pop();"]
        if ops[0].type == "mem":
            rhs = self._fpu_mem_value(ops[0], integer=integer)
            return [combine(self._fp(0), rhs)]
        if ops[0].type == "reg":
            di = self._st_index(ops[0].reg or "st(0)")
            if len(ops) >= 2 and ops[1].type == "reg":
                si = self._st_index(ops[1].reg or "st(0)")
                lines = [combine(self._fp(di), self._fp(si))]
            elif pops:
                # faddp st(i): st(i) = st(i) op st(0), then pop.
                lines = [combine(self._fp(di), self._fp(0))]
            else:
                lines = [combine(self._fp(0), self._fp(di))]
            if pops:
                lines.append("sab_rc_fp_pop();")
            return lines
        return self._unsupported(insn, ctx)

    # ── SSE ─────────────────────────────────────────────────────────────
    def _lift_sse(self, insn: Instruction, ctx: _Ctx) -> list[str]:
        m = insn.mnemonic
        ops = insn.operands
        if m in ("movups", "movaps", "movdqu", "movdqa"):
            if len(ops) < 2:
                return []
            dst, src = ops[0], ops[1]
            if dst.type == "reg" and (dst.reg or "").startswith("xmm"):
                if src.type == "mem":
                    return [f"{self._xmm(dst.reg or '')} = sab_rc_xmm_load({self._mem_addr(src)});"]
                return [f"{self._xmm(dst.reg or '')} = {self._xmm(src.reg or '')};"]
            if dst.type == "mem" and src.type == "reg":
                return [f"sab_rc_xmm_store({self._mem_addr(dst)}, {self._xmm(src.reg or '')});"]
            return []
        if m in ("movss", "movsd") and ops and ops[0].type == "reg" and (ops[0].reg or "").startswith("xmm"):
            dst = self._xmm(ops[0].reg or "")
            if len(ops) >= 2 and ops[1].type == "mem":
                if m == "movss":
                    return [
                        f"{{ sab_rc_xmm _v; memset(&_v, 0, sizeof(_v)); _v.f[0] = MEMF({self._mem_addr(ops[1])}); {dst} = _v; }}"
                    ]
                return [
                    f"{{ sab_rc_xmm _v; memset(&_v, 0, sizeof(_v)); _v.d[0] = MEMD({self._mem_addr(ops[1])}); {dst} = _v; }}"
                ]
            if len(ops) >= 2 and ops[1].type == "reg":
                return [f"if (0) {{}} /* {m} {insn.op_str} */"]
            return []
        if m in ("movd", "movq"):
            if len(ops) < 2:
                return []
            dst, src = ops[0], ops[1]
            if dst.type == "reg" and (dst.reg or "").startswith("xmm"):
                size = 4 if m == "movd" else 8
                if src.type == "mem":
                    expr = f"MEM{size * 8}({self._mem_addr(src)})"
                else:
                    expr = self._read(src, size)
                return [f"{{ sab_rc_xmm _v; memset(&_v, 0, sizeof(_v)); _v.q[0] = (uint64_t)({expr}); {self._xmm(dst.reg or '')} = _v; }}"]
            if src.type == "reg" and (src.reg or "").startswith("xmm"):
                expr = f"{self._xmm(src.reg or '')}.q[0]"
                return self._write(dst, expr, 4 if m == "movd" else 8)
            return []
        if m in ("xorps", "pxor", "andps", "pand", "orps", "por", "addps", "subps", "mulps", "divps"):
            if len(ops) < 2:
                return []
            dst, src = ops[0], ops[1]
            if dst.type != "reg" or not (dst.reg or "").startswith("xmm"):
                return []
            if src.type == "mem":
                src_expr = f"sab_rc_xmm_load({self._mem_addr(src)})"
            else:
                src_expr = self._xmm(src.reg or "")
            fn = {
                "xorps": "sab_rc_xmm_xor", "pxor": "sab_rc_xmm_xor",
                "andps": "sab_rc_xmm_and", "pand": "sab_rc_xmm_and",
                "orps": "sab_rc_xmm_or", "por": "sab_rc_xmm_or",
                "addps": "sab_rc_xmm_addps", "subps": "sab_rc_xmm_subps",
                "mulps": "sab_rc_xmm_mulps", "divps": "sab_rc_xmm_divps",
            }[m]
            return [f"{self._xmm(dst.reg or '')} = {fn}({self._xmm(dst.reg or '')}, {src_expr});"]
        if m in ("comiss", "ucomiss", "comisd", "ucomisd"):
            if len(ops) < 2:
                return []
            src = ops[1]
            if src.type == "mem":
                if m.endswith("sd"):
                    rhs = f"(long double)MEMD({self._mem_addr(src)})"
                else:
                    rhs = f"(long double)MEMF({self._mem_addr(src)})"
            else:
                if m.endswith("sd"):
                    rhs = f"(long double){self._xmm(src.reg or '')}.d[0]"
                else:
                    rhs = f"(long double){self._xmm(src.reg or '')}.f[0]"
            return [f"sab_rc_comiss({self._xmm(ops[0].reg or '')}{'.d[0]' if m.endswith('sd') else '.f[0]'}, {rhs}, &fl);"]
        if m == "movmskps":
            if len(ops) < 2:
                return []
            src = self._xmm(ops[1].reg or "")
            expr = ("((((" + src + ").u[0] >> 31) & 1u)) | "
                    "((((" + src + ").u[1] >> 31) & 1u) << 1) | "
                    "((((" + src + ").u[2] >> 31) & 1u) << 2) | "
                    "((((" + src + ").u[3] >> 31) & 1u) << 3)")
            return self._write(ops[0], expr, 4)
        return self._unsupported(insn, ctx)
