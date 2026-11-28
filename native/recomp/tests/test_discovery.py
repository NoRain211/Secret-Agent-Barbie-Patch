"""End-to-end discovery and emission on a synthetic PE.

The PE is assembled and linked at test time with i686-w64-mingw32-gcc.  It has
a direct call graph, a vtable of function pointers in ``.data`` and a switch
jump table embedded in ``.text`` -- the three ways real function starts are
discovered -- plus enough padding to make coverage less than 100%.
"""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

from native.recomp.cfg import Analysis
from native.recomp.emit import emit
from native.recomp.pe import PEImage
from native.recomp.verify import verify_compile

ROOT = Path(__file__).resolve().parents[3]
MINI_ASM = r"""
.intel_syntax noprefix
.text
.globl _entry
_entry:
    mov ecx, 1
    call dispatch
    call func_a
    call func_b
    ret
.org 0x20
.globl func_a
func_a:
    mov eax, 1
    ret
.org 0x40
.globl func_b
func_b:
    jmp func_c
.org 0x60
.globl func_c
func_c:
    mov eax, 3
    ret
.org 0x80
.globl dispatch
dispatch:
    cmp ecx, 3
    jae out
    jmp dword ptr [ecx*4 + jt]
.org 0xA0
case0:
    mov eax, 10
    ret
.org 0xA6
case1:
    mov eax, 11
    ret
.org 0xAC
case2:
    mov eax, 12
    ret
.org 0xB2
out:
    xor eax, eax
    ret
.org 0xC0
jt:
    .long case0, case1, case2
.data
.globl vtable
vtable:
    .long func_a, func_b, func_c, dispatch
"""


@pytest.fixture(scope="module")
def mini_exe(tmp_path_factory) -> str:
    directory = tmp_path_factory.mktemp("mini-pe")
    asm = directory / "mini.S"
    exe = directory / "mini.exe"
    asm.write_text(MINI_ASM, encoding="utf-8")
    subprocess.run(
        [
            "i686-w64-mingw32-gcc",
            "-nostdlib",
            "-Wl,-e,_entry",
            "-Wl,--dynamicbase",
            "-Wl,--image-base,0x400000",
            str(asm),
            "-o",
            str(exe),
        ],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    return str(exe)


@pytest.fixture(scope="module")
def analysis(mini_exe):
    image = PEImage(mini_exe)
    result = Analysis(image)
    functions = result.run()
    return image, functions, result


def test_discovers_call_graph_vtable_and_switch(analysis):
    image, functions, result = analysis
    starts = set(functions)
    assert {0x401000, 0x401020, 0x401040, 0x401060, 0x401080} <= starts
    # The switch arms are labels inside dispatch, not functions.
    assert not ({0x4010A0, 0x4010A6, 0x4010AC} & starts)
    dispatch = functions[0x401080]
    assert list(dispatch.jump_tables) == [0x4010C0]
    assert dispatch.jump_tables[0x4010C0] == [0x4010A0, 0x4010A6, 0x4010AC]
    stats = result.stats
    assert stats.functions == len(functions)
    assert stats.coverage_percent > 25.0
    assert stats.bad_decodes == 0


def test_emit_table_cmake_and_manifest(analysis, tmp_path):
    image, functions, result = analysis
    out = tmp_path / "gen"
    emitted = emit(image, functions, result.stats, out)
    assert emitted.function_count == len(functions)
    assert (out / "func_table.c").is_file()
    assert (out / "recomp_helpers.h").is_file()
    assert (out / "recomp_state.c").is_file()
    table = (out / "func_table.c").read_text()
    assert "sab_recomp_funcs[]" in table
    assert "0x00401000u" in table
    assert "sab_recomp_entry_va = 0x00401000u" in table
    # Table entries are sorted by VA.
    addresses = [
        int(line.split("0x")[1].split("u")[0], 16)
        for line in table.splitlines()
        if line.strip().startswith("{ 0x")
    ]
    assert addresses == sorted(addresses)
    cmake = (out / "sources.cmake").read_text()
    assert "SAB_GEN_SOURCES" in cmake
    assert f'"{out.resolve()}/func_table.c"' in cmake
    # Every generated .c is in the list.
    listed = {
        Path(line.strip().strip('"')).name
        for line in cmake.splitlines()
        if line.strip().startswith('"')
    }
    generated = {path.name for path in out.glob("*.c")}
    assert listed == generated
    manifest = (out / "manifest.json").read_text()
    assert '"entry_va": "0x00401000"' in manifest


def test_generated_sources_compile(analysis, tmp_path):
    image, functions, result = analysis
    out = tmp_path / "gen"
    emit(image, functions, result.stats, out)
    sources = [str(path) for path in sorted(out.glob("*.c"))]
    compiled = verify_compile(
        sources,
        [str(ROOT / "native" / "runtime" / "include"),
         str(ROOT / "native" / "runtime" / "core" / "include"), str(out)],
        jobs=4,
    )
    assert compiled.failed == [], compiled.failed
    assert compiled.ok == len(sources)


def test_generated_code_runs_entry(analysis, tmp_path):
    """Link the generated chunks with a stub runtime and execute the entry.

    This catches the failures that a compile-only check cannot: stack
    discipline, the jump-table dispatch and the generated dispatch table.
    """
    image, functions, result = analysis
    out = tmp_path / "gen"
    emit(image, functions, result.stats, out)
    main = r"""
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include "sab/guest.h"
#include "recomp_helpers.h"
#include "recomp_funcs.h"
uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp, g_seh_ebp, g_fs_base;
uint8_t* g_mem;
void sab_icall(uint32_t va) {
    size_t i;
    for (i = 0; i < sab_recomp_func_count; ++i)
        if (sab_recomp_funcs[i].va == va) { sab_recomp_funcs[i].fn(); return; }
    fprintf(stderr, "unresolved icall %08X\n", va);
    exit(3);
}
void sab_unimplemented(const char* what) { fprintf(stderr, "unimplemented %s\n", what); }
void sab_log(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}
_Noreturn void sab_fatal(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    abort();
}
int main(void) {
    size_t i;
    g_mem = mmap(NULL, (size_t)0x100000000ull, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (g_mem == MAP_FAILED) return 2;
    g_fs_base = 0x00010000u;
    g_esp = 0x017FFFF0u;
    sab_wr32(g_esp, 0xDEADBEEFu);
    /* The runtime loads the PE image; the test copies the switch table. */
    MEM32(0x4010C0) = 0x4010A0u;
    MEM32(0x4010C4) = 0x4010A6u;
    MEM32(0x4010C8) = 0x4010ACu;
    for (i = 0; i < sab_recomp_func_count; ++i) {
        if (sab_recomp_funcs[i].va == sab_recomp_entry_va) {
            sab_recomp_funcs[i].fn();
            break;
        }
    }
    if (g_eax != 3) {
        fprintf(stderr, "entry returned %u, expected 3\n", g_eax);
        return 1;
    }
    if (g_esp != 0x017FFFF4u) {
        fprintf(stderr, "esp = %08X\n", g_esp);
        return 1;
    }
    return 0;
}
"""
    main_path = tmp_path / "main.c"
    main_path.write_text(main, encoding="utf-8")
    binary = tmp_path / "mini-run"
    sources = [str(path) for path in sorted(out.glob("*.c"))]
    command = [
        "gcc",
        "-std=gnu11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-O0",
        "-I",
        str(ROOT / "native" / "runtime" / "include"),
        "-I",
        str(ROOT / "native" / "runtime" / "core" / "include"),
        "-I",
        str(out),
        str(main_path),
    ] + sources + ["-o", str(binary), "-lm"]
    built = subprocess.run(
        command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    assert built.returncode == 0, built.stderr
    run = subprocess.run(
        [str(binary)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    assert run.returncode == 0, run.stderr
