"""Test harness: assemble a snippet, lift it, compile and run it.

The tests are deliberately end-to-end at the instruction level: GNU as
assembles the same bytes the game would contain, the lifter turns them into C,
and the C is compiled with the real `recomp_helpers.h` against a small stub of
the runtime symbols.  Nothing here needs the game or a display.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import textwrap
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from native.recomp.cfg import FunctionCFG
from native.recomp.disasm import Disassembler
from native.recomp.lift import Lifter

REPO_ROOT = Path(__file__).resolve().parents[3]
HEADER_DIR = REPO_ROOT / "native" / "recomp"
RUNTIME_INCLUDE = REPO_ROOT / "native" / "runtime" / "include"
CORE_INCLUDE = REPO_ROOT / "native" / "runtime" / "core" / "include"

CC = shutil.which("gcc")
MINGW_CC = shutil.which("i686-w64-mingw32-gcc")
MINGW_OBJCOPY = shutil.which("i686-w64-mingw32-objcopy")

TOOLS_AVAILABLE = all((CC, MINGW_CC, MINGW_OBJCOPY))


def require_tools() -> None:
    if not TOOLS_AVAILABLE:
        import pytest

        pytest.skip("i686-w64-mingw32-gcc/objcopy and gcc are required")


def assemble(source: str, tmp_path: Path) -> bytes:
    """Assemble one .S file and return its .text bytes."""
    require_tools()
    asm = tmp_path / "snippet.S"
    obj = tmp_path / "snippet.o"
    binary = tmp_path / "snippet.bin"
    asm.write_text(
        ".intel_syntax noprefix\n.text\n" + source + "\n", encoding="utf-8"
    )
    subprocess.run(
        [MINGW_CC, "-c", str(asm), "-o", str(obj)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    subprocess.run(
        [MINGW_OBJCOPY, "-O", "binary", "--only-section=.text", str(obj), str(binary)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    return binary.read_bytes()


def decode_cfg(code: bytes, va: int, end: int | None = None) -> FunctionCFG:
    """Decode the reachable instructions of a small assembled function."""
    cfg = FunctionCFG(start=va)
    disasm = Disassembler()
    limit = end if end is not None else va + len(code)
    work = [va]
    while work:
        address = work.pop()
        while True:
            if address in cfg.instructions or not (va <= address < limit):
                break
            offset = address - va
            insn = disasm.decode_one(code[offset : offset + 15], address)
            if insn is None:
                cfg.bad_addresses.add(address)
                break
            cfg.instructions[address] = insn
            nxt = address + insn.size
            m = insn.mnemonic
            if m == "call":
                if insn.call_target is not None and va <= insn.call_target < limit:
                    cfg.calls.add(insn.call_target)
                work.append(nxt)
                break
            if m == "jmp":
                if insn.jump_target is not None:
                    target = insn.jump_target
                    if va <= target < limit:
                        cfg.leaders.add(target)
                        work.append(target)
                    else:
                        cfg.tail_targets.add(target)
                else:
                    cfg.indirect_jumps.add(insn.address)
                break
            if m.startswith("j") or m in (
                "loop", "loope", "loopne", "jecxz", "jcxz"
            ):
                if insn.jump_target is not None:
                    target = insn.jump_target
                    if va <= target < limit:
                        cfg.leaders.add(target)
                        work.append(target)
                    else:
                        cfg.tail_targets.add(target)
                work.append(nxt)
                break
            if m in ("ret", "retn", "retf", "int3", "hlt", "ud2", "lcall"):
                break
            address = nxt
    return cfg


class CodeImage:
    """Minimal stand-in for PEImage.read over assembled test code."""

    def __init__(self, code: bytes, va: int):
        self.code = code
        self.va = va

    def read(self, va: int, size: int) -> bytes:
        offset = va - self.va
        return self.code[offset : offset + size] if offset >= 0 else b""


def lift_code(
    code: bytes,
    va: int,
    *,
    emitted: set[int] | None = None,
    seh_prologs: set[int] | None = None,
    seh_epilog: int | None = None,
    image: CodeImage | None = None,
) -> str:
    cfg = decode_cfg(code, va)
    functions = {va: cfg}
    if emitted:
        functions.update({addr: FunctionCFG(start=addr) for addr in emitted})
    lifter = Lifter(
        image, functions, seh_prologs=seh_prologs, seh_epilog=seh_epilog
    )
    return lifter.lift(cfg).text


_HARNESS_PREAMBLE = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "recomp_helpers.h"

uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp, g_seh_ebp;
uint32_t g_fs_base;
uint8_t* g_mem;

uint32_t sab_rc_ebp;
long double sab_rc_fp_stack[8];
int sab_rc_fp_top;
uint16_t sab_rc_fp_cw = 0x027Fu;
uint16_t sab_rc_fp_sw;
sab_rc_xmm sab_rc_xmm_regs[8];

static int g_unimplemented_count;
static char g_last_unimplemented[256];

void (*g_test_icall)(uint32_t);

void sab_icall(uint32_t va) {
    if (g_test_icall) {
        g_test_icall(va);
        return;
    }
    fprintf(stderr, "sab_icall(0x%08X) with no handler\n", va);
    exit(3);
}

void sab_unimplemented(const char* what) {
    ++g_unimplemented_count;
    snprintf(g_last_unimplemented, sizeof(g_last_unimplemented), "%s", what);
}

void sab_log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

_Noreturn void sab_fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "check failed at %s:%d: %s\n", __FILE__,       \
                    __LINE__, #cond);                                      \
            return 1;                                                      \
        }                                                                  \
    } while (0)

static void map_memory(void) {
    g_mem = (uint8_t*)mmap(NULL, (size_t)0x100000000ull,
                           PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                           -1, 0);
    if (g_mem == MAP_FAILED) {
        perror("mmap guest memory");
        exit(2);
    }
}
"""


def build_harness(
    functions: list[str],
    *,
    setup: str = "",
    calls: str = "",
    checks: str = "",
    extra_c: str = "",
) -> str:
    names = []
    for body in functions:
        for line in body.splitlines():
            line = line.strip()
            if line.startswith("void sub_") and line.endswith("(void)"):
                names.append(line[len("void "):-len("(void)")])
                break
    prototypes = "\n".join(f"void {name}(void);" for name in names)
    return (
        _HARNESS_PREAMBLE
        + "\n"
        + prototypes
        + "\n"
        + extra_c
        + "\n"
        + "\n".join(functions)
        + "\n"
        + "int main(void) {\n"
        + "    map_memory();\n"
        + "    g_fs_base = 0x00010000u;\n"
        + "    g_esp = 0x017FFFF0u;\n"
        + "    sab_wr32(g_esp, 0xDEADBEEFu);\n"
        + "    sab_rc_fp_cw = 0x027Fu;\n"
        + textwrap.indent(textwrap.dedent(setup), "    ")
        + "\n"
        + textwrap.indent(textwrap.dedent(calls), "    ")
        + "\n"
        + textwrap.indent(textwrap.dedent(checks), "    ")
        + "\n    fprintf(stderr, \"unimplemented=%d last=%s\\n\",\n"
        + "            g_unimplemented_count, g_last_unimplemented);\n"
        + "    return 0;\n"
        + "}\n"
    )


@dataclass
class RunResult:
    returncode: int
    stdout: str
    stderr: str
    c_source: str = ""

    @property
    def ok(self) -> bool:
        return self.returncode == 0


def compile_and_run(
    c_source: str,
    tmp_path: Path,
    *,
    extra_flags: list[str] | None = None,
) -> RunResult:
    require_tools()
    source = tmp_path / "harness.c"
    binary = tmp_path / "harness"
    source.write_text(c_source, encoding="utf-8")
    command = [
        CC,
        "-std=gnu11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-O0",
        "-fno-strict-aliasing",
        "-I",
        str(HEADER_DIR),
        "-I",
        str(RUNTIME_INCLUDE),
        "-I",
        str(CORE_INCLUDE),
        str(source),
        "-o",
        str(binary),
        "-lm",
    ]
    command += extra_flags or []
    build = subprocess.run(
        command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    if build.returncode != 0:
        return RunResult(
            returncode=build.returncode,
            stdout=build.stdout,
            stderr=build.stderr,
            c_source=c_source,
        )
    run = subprocess.run(
        [str(binary)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env={**os.environ, "LC_ALL": "C"},
        timeout=30,
    )
    return RunResult(
        returncode=run.returncode,
        stdout=run.stdout,
        stderr=run.stderr,
        c_source=c_source,
    )


def run_snippet(
    asm: str,
    tmp_path: Path,
    *,
    va: int = 0x401000,
    functions: list[tuple[bytes, int]] | None = None,
    setup: str = "",
    calls: str = "",
    checks: str = "",
    extra_c: str = "",
) -> RunResult:
    """Assemble, lift and run one or more functions.

    ``functions`` is an optional list of extra ``(code, va)`` bodies.  The main
    snippet is at ``va`` and is called by default.
    """
    code = assemble(asm, tmp_path)
    bodies_in = [(code, va)] + list(functions or [])
    all_starts = {entry_va for _, entry_va in bodies_in}
    bodies = [
        lift_code(body_code, body_va, emitted=all_starts)
        for body_code, body_va in bodies_in
    ]
    if not calls:
        calls = "sub_%08X();\n" % va
    source = build_harness(
        bodies,
        setup=setup,
        calls=calls,
        checks=checks,
        extra_c=extra_c,
    )
    return compile_and_run(source, tmp_path)


def run_layout(
    asm: str,
    tmp_path: Path,
    *,
    va: int = 0x401000,
    offsets: list[int],
    setup: str = "",
    calls: str = "",
    checks: str = "",
    extra_c: str = "",
) -> RunResult:
    """Assemble one object laid out with ``.org`` and lift it as several
    functions starting at ``va + offsets``.  Relative calls between them are
    resolved by the assembler, so this is how the tests exercise direct calls.
    """
    code = assemble(asm, tmp_path)
    starts = [va + offset for offset in offsets]
    bodies = []
    for index, start in enumerate(starts):
        begin = start - va
        end = starts[index + 1] - va if index + 1 < len(starts) else len(code)
        bodies.append(lift_code(code[begin:end], start, emitted=set(starts),
                                image=CodeImage(code, va)))
    if not calls:
        calls = "sub_%08X();\n" % va
    source = build_harness(
        bodies,
        setup=setup,
        calls=calls,
        checks=checks,
        extra_c=extra_c,
    )
    return compile_and_run(source, tmp_path)
