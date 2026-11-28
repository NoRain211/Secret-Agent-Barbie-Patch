"""Command line entry point for the static recompiler.

Run from the repository root:

    native/recomp/.venv/bin/python -m native.recomp \
        --exe /path/to/SecretAgent.exe --out native/gen --verify
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

from .cfg import Analysis
from .emit import emit
from .pe import PEImage, PEError
from .verify import verify_compile


def _repo_root() -> Path:
    # native/recomp/cli.py -> native/recomp -> native -> repository root
    return Path(__file__).resolve().parents[2]


def _default_exe() -> str | None:
    game_dir = os.environ.get("SAB_GAME_DIR")
    if game_dir:
        candidate = Path(game_dir) / "SecretAgent.exe"
        if candidate.is_file():
            return str(candidate)
    return None


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="python3 -m native.recomp",
        description="Static x86-to-C recompiler for Secret Agent Barbie",
    )
    parser.add_argument(
        "--exe",
        default=_default_exe(),
        help="path to the player's SecretAgent.exe "
        "(default: $SAB_GAME_DIR/SecretAgent.exe)",
    )
    parser.add_argument(
        "--out",
        default=str(_repo_root() / "native" / "gen"),
        help="output directory (default: native/gen)",
    )
    parser.add_argument(
        "--chunk-size",
        type=int,
        default=128,
        help="functions per generated .c file (default: 128)",
    )
    parser.add_argument(
        "--verify",
        action="store_true",
        help="compile every generated .c with gcc -std=gnu11 -Wall -Wextra -Werror",
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=None,
        help="parallel compile jobs for --verify (default: number of CPUs)",
    )
    parser.add_argument(
        "--quiet",
        action="store_true",
        help="only print the final summary",
    )
    parser.add_argument(
        "--verbose",
        action="store_true",
        help="print per-pass discovery statistics",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if not args.exe:
        print(
            "error: --exe is required (or set SAB_GAME_DIR to the game directory)",
            file=sys.stderr,
        )
        return 2

    try:
        image = PEImage(args.exe)
    except (OSError, PEError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    print(image.describe())

    analysis = Analysis(image, verbose=args.verbose)
    functions = analysis.run()
    stats = analysis.stats
    assert stats is not None

    print()
    print("Function discovery")
    print(f"  functions:        {stats.functions}")
    print(f"  instructions:     {stats.instructions}")
    print(f"  .text coverage:   {stats.covered_bytes}/{stats.text_bytes} bytes "
          f"({stats.coverage_percent:.2f}%)")
    print(f"  uncovered:        {stats.uncovered_bytes} bytes")
    print(f"  jump tables:      {stats.jump_tables} "
          f"({stats.jump_table_arms} arms)")
    print(f"  direct calls:     {stats.direct_calls}")
    print(f"  indirect jumps:   {stats.indirect_jumps}")
    print(f"  dropped seeds:    {stats.dropped_seeds}")
    print(f"  rejected seeds:   {stats.rejected_functions}")
    print(f"  decode failures:  {stats.bad_decodes}")
    if stats.bad_addresses:
        sample = ", ".join(f"0x{va:08X}" for va in stats.bad_addresses[:6])
        print(f"  failure sites:    {sample}"
              + (" ..." if len(stats.bad_addresses) > 6 else ""))
    if stats.gaps:
        largest = sorted(stats.gaps, key=lambda item: item[1], reverse=True)[:5]
        print("  largest gaps:     " + ", ".join(
            f"0x{va:08X}+{size}" for va, size in largest
        ))

    emitted = emit(
        image,
        functions,
        stats,
        args.out,
        chunk_size=args.chunk_size,
        verbose=not args.quiet,
    )

    print()
    print("Generated output")
    print(f"  directory:        {emitted.output_dir}")
    print(f"  functions:        {emitted.function_count} "
          f"({len(emitted.stub_functions)} stubbed)")
    print(f"  files:            {len(emitted.files)}")
    print(f"  C size:           {emitted.total_bytes / 1024:.1f} KiB")
    if emitted.seh_prologs or emitted.seh_epilog is not None:
        prologs = ", ".join(f"0x{va:08X}" for va in emitted.seh_prologs) or "none"
        epilog = f"0x{emitted.seh_epilog:08X}" if emitted.seh_epilog else "none"
        print(f"  SEH helpers:      prolog(s) {prologs}, epilog {epilog}")
    if emitted.unsupported:
        print("  unsupported:      " + ", ".join(
            f"{name} x{count}" for name, count in sorted(
                emitted.unsupported.items(), key=lambda item: -item[1]
            )[:20]
        ))
    if emitted.warnings:
        print(f"  warnings:         {len(emitted.warnings)} "
              "(first: " + emitted.warnings[0] + ")")

    if args.verify:
        print()
        include_dirs = [
            str(_repo_root() / "native" / "runtime" / "include"),
            str(_repo_root() / "native" / "runtime" / "core" / "include"),
            emitted.output_dir,
        ]
        sources = [str(Path(emitted.output_dir) / name) for name in emitted.files]
        result = verify_compile(
            sources, include_dirs, jobs=args.jobs
        )
        print(f"Compile check: {result.ok}/{result.total} translation units OK")
        if result.failed:
            for path, output in result.failed[:10]:
                print(f"  FAILED {path}", file=sys.stderr)
                print(output[:4000], file=sys.stderr)
            return 1

    return 0
