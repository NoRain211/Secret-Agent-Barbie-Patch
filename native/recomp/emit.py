"""C emission: chunks, function prototypes, dispatch table and CMake list.

Output layout (all under ``--out``, normally the gitignored ``native/gen/``):

``recomp_helpers.h``   copied helper header (never edit generated output)
``recomp_funcs.h``     prototypes for every generated function
``recomp_state.c``     x87/XMM/ebp bridge state shared by the chunks
``recomp_000.c`` ...   the lifted functions, split for parallel builds
``func_table.c``       ``sab_recomp_funcs``, ``sab_recomp_func_count``,
                       ``sab_recomp_entry_va``
``sources.cmake``      ``SAB_GEN_SOURCES`` with absolute paths
``manifest.json``      function map and statistics (derived, gitignored)

The generated C includes ``recomp_helpers.h`` and ``recomp_funcs.h`` from its
own directory; the core only needs ``runtime/include`` on its include path.
"""

from __future__ import annotations

import json
import os
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Optional

from .cfg import AnalysisStats, FunctionCFG
from .lift import Lifter
from .pe import PEImage

_HEADER_TEMPLATE = Path(__file__).with_name("recomp_helpers.h")

_STATE_C = """/* Shared architectural state for the recompiled code.
 * x87 state is global because Win32 returns floats in st(0); the ebp bridge
 * lets frameless bodies and adjustor thunks see their caller's frame.
 */
#include "recomp_helpers.h"

uint32_t sab_rc_ebp;
long double sab_rc_fp_stack[8];
int sab_rc_fp_top;
uint16_t sab_rc_fp_cw = 0x027Fu; /* Win32 default: round nearest, 53-bit */
uint16_t sab_rc_fp_sw;
sab_rc_xmm sab_rc_xmm_regs[8];
"""


@dataclass
class EmitStats:
    output_dir: str
    files: list[str] = field(default_factory=list)
    total_bytes: int = 0
    function_count: int = 0
    lifted_functions: int = 0
    stub_functions: list[int] = field(default_factory=list)
    unsupported: dict[str, int] = field(default_factory=dict)
    warnings: list[str] = field(default_factory=list)
    seh_prologs: list[int] = field(default_factory=list)
    seh_epilog: Optional[int] = None


def _write_if_changed(path: Path, text: str) -> bool:
    try:
        if path.read_text(encoding="utf-8") == text:
            return False
    except OSError:
        pass
    path.write_text(text, encoding="utf-8")
    return True


def detect_seh_helpers(
    image: PEImage, functions: dict[int, FunctionCFG]
) -> tuple[set[int], Optional[int]]:
    """Find the CRT's SEH helper pair from its byte signature.

    MSVC 6 inlines most SEH frame setup; a title that uses ``_try`` with a
    large frame may still link ``__SEH_prolog``/``__SEH_epilog``.  The caller
    publishes ``g_seh_ebp`` before the call and reads it back afterwards, so
    only the helpers need detecting.
    """
    prolog_marker = b"\x64\xa1\x00\x00\x00\x00"  # mov eax, fs:[0]
    prolog_lea = (b"\x8d\x6c\x24\x10", b"\x8d\x6c\x24\x0c")  # lea ebp,[esp+N]
    epilog_marker = b"\x64\x89\x0d\x00\x00\x00\x00"  # mov fs:[0], ecx
    epilog_alt = b"\xc9\x51\xc3"  # leave; push ecx; ret
    prologs: set[int] = set()
    epilog: Optional[int] = None
    for start, cfg in sorted(functions.items()):
        body = image.read(start, min(cfg.size, 256), zero_fill=False)
        if (
            len(body) <= 128
            and prolog_marker in body
            and any(marker in body for marker in prolog_lea)
        ):
            prologs.add(start)
        elif (
            epilog is None
            and len(body) <= 64
            and epilog_marker in body
            and epilog_alt in body
        ):
            epilog = start
    return prologs, epilog


def emit(
    image: PEImage,
    functions: dict[int, FunctionCFG],
    stats: AnalysisStats,
    out_dir: str | os.PathLike[str],
    *,
    chunk_size: int = 128,
    verbose: bool = False,
) -> EmitStats:
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)

    seh_prologs, seh_epilog = detect_seh_helpers(image, functions)
    lifter = Lifter(
        image,
        functions,
        seh_prologs=seh_prologs,
        seh_epilog=seh_epilog,
    )

    # Build every function body first.  A failure becomes an explicit stub so
    # one bad seed cannot take down the whole build.
    bodies: dict[int, str] = {}
    stubs: list[int] = []
    unsupported_totals: dict[str, int] = {}
    warnings: list[str] = []
    for start in sorted(functions):
        cfg = functions[start]
        try:
            result = lifter.lift(cfg)
        except Exception as exc:  # pragma: no cover - defensive
            stubs.append(start)
            warnings.append(f"lifter error at 0x{start:08X}: {exc}")
            bodies[start] = (
                f"/* 0x{start:08X}: lifter error: {exc} */\n"
                f"void sub_{start:08X}(void)\n"
                "{\n"
                f'    sab_unimplemented("lifter error at 0x{start:08X}");\n'
                "}\n"
            )
            continue
        bodies[start] = result.text
        for name, count in _count_unsupported(result.unsupported).items():
            unsupported_totals[name] = unsupported_totals.get(name, 0) + count
        warnings.extend(result.warnings)

    starts = sorted(bodies)
    chunks: list[list[int]] = [
        starts[i : i + chunk_size] for i in range(0, len(starts), chunk_size)
    ]

    emit_stats = EmitStats(
        output_dir=str(out),
        function_count=len(starts),
        lifted_functions=len(starts) - len(stubs),
        stub_functions=stubs,
        unsupported=unsupported_totals,
        warnings=warnings,
        seh_prologs=sorted(seh_prologs),
        seh_epilog=seh_epilog,
    )

    # Helper header and shared state.
    header_text = _HEADER_TEMPLATE.read_text(encoding="utf-8")
    _write_if_changed(out / "recomp_helpers.h", header_text)
    _write_if_changed(out / "recomp_state.c", _STATE_C)

    prototypes = [
        "/* Prototypes for the recompiled functions. */",
        "#ifndef SAB_RECOMP_FUNCS_H",
        "#define SAB_RECOMP_FUNCS_H",
        "",
        "#ifdef __cplusplus",
        'extern "C" {',
        "#endif",
        "",
    ]
    prototypes += [f"void sub_{start:08X}(void);" for start in starts]
    prototypes += [
        "",
        "#ifdef __cplusplus",
        "}",
        "#endif",
        "#endif /* SAB_RECOMP_FUNCS_H */",
        "",
    ]
    _write_if_changed(out / "recomp_funcs.h", "\n".join(prototypes))

    # Remove stale chunks from an earlier, larger run.  Only our own naming
    # pattern is touched.
    for old in out.glob("recomp_*.c"):
        if old.name in ("recomp_state.c",):
            continue
        if re.fullmatch(r"recomp_\d+\.c", old.name):
            old.unlink()

    sources: list[str] = [str((out / "recomp_state.c").resolve())]
    manifest_functions = []
    total_bytes = 0
    for index, chunk in enumerate(chunks):
        name = f"recomp_{index:03d}.c"
        path = out / name
        parts = [
            "/* Generated by native/recomp.  Do not edit. */",
            '#include "recomp_helpers.h"',
            '#include "recomp_funcs.h"',
            "",
        ]
        for start in chunk:
            parts.append(bodies[start])
        text = "\n".join(parts)
        _write_if_changed(path, text)
        total_bytes += len(text)
        sources.append(str(path.resolve()))
        for start in chunk:
            cfg = functions[start]
            manifest_functions.append(
                {
                    "va": f"0x{start:08X}",
                    "size": cfg.size,
                    "instructions": len(cfg.instructions),
                    "file": name,
                }
            )

    # Dispatch table.
    table = [
        "/* Generated by native/recomp.  Do not edit. */",
        "#include <stddef.h>",
        '#include "sab/guest.h"',
        '#include "recomp_funcs.h"',
        "",
        "const struct sab_func_entry sab_recomp_funcs[] = {",
    ]
    for start in starts:
        table.append(f"    {{ 0x{start:08X}u, sub_{start:08X} }},")
    table += [
        "};",
        "const size_t sab_recomp_func_count =",
        "    sizeof(sab_recomp_funcs) / sizeof(sab_recomp_funcs[0]);",
        f"const uint32_t sab_recomp_entry_va = 0x{image.entry_va:08X}u;",
        "",
    ]
    table_text = "\n".join(table)
    _write_if_changed(out / "func_table.c", table_text)
    total_bytes += len(table_text)
    sources.append(str((out / "func_table.c").resolve()))

    # SAB_GEN_SOURCES (absolute, as the core's CMake includes this file).
    cmake = [
        "# Generated by native/recomp.  Do not edit.",
        "set(SAB_GEN_SOURCES",
    ]
    cmake += [f'    "{source}"' for source in sources]
    cmake += [")", ""]
    _write_if_changed(out / "sources.cmake", "\n".join(cmake))

    emit_stats.files = [Path(s).name for s in sources]
    emit_stats.total_bytes = total_bytes

    manifest = {
        "exe": str(Path(image.path).resolve()),
        "entry_va": f"0x{image.entry_va:08X}",
        "image_base": f"0x{image.base:08X}",
        "text": {
            "va": f"0x{image.text.va:08X}",
            "size": image.text.virtual_size,
        },
        "stats": {
            "functions": stats.functions,
            "instructions": stats.instructions,
            "covered_bytes": stats.covered_bytes,
            "uncovered_bytes": stats.uncovered_bytes,
            "coverage_percent": round(stats.coverage_percent, 3),
            "jump_tables": stats.jump_tables,
            "jump_table_arms": stats.jump_table_arms,
            "direct_calls": stats.direct_calls,
            "indirect_jumps": stats.indirect_jumps,
            "reloc_code_values": stats.reloc_code_values,
            "text_code_values": stats.text_code_values,
            "external_code_values": stats.external_code_values,
            "rejected_functions": stats.rejected_functions,
            "dropped_seeds": stats.dropped_seeds,
            "decode_passes": stats.decode_passes,
            "bad_decode_sites": [f"0x{va:08X}" for va in stats.bad_addresses],
        },
        "seh_prologs": [f"0x{va:08X}" for va in sorted(seh_prologs)],
        "seh_epilog": f"0x{seh_epilog:08X}" if seh_epilog else None,
        "unsupported": unsupported_totals,
        "stub_functions": [f"0x{va:08X}" for va in stubs],
        "functions": manifest_functions,
    }
    _write_if_changed(
        out / "manifest.json", json.dumps(manifest, indent=2) + "\n"
    )

    if verbose:
        print(f"wrote {len(chunks)} chunk(s), {len(starts)} functions, "
              f"{total_bytes / 1024:.0f} KiB of C")
    return emit_stats


def _count_unsupported(messages: Iterable[str]) -> dict[str, int]:
    counts: dict[str, int] = {}
    for message in messages:
        # "mnemonic op_str at 0x..." -> mnemonic
        name = message.split(" ", 1)[0]
        counts[name] = counts.get(name, 0) + 1
    return counts
