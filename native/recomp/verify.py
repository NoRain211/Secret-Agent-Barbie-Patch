"""Compile check for generated C.

The core links the generated chunk list; there is no runnable game here (the
runtime's `main` and bridges are built by other workstreams), but every
generated translation unit must compile against `sab/guest.h` on its own.
This runs gcc on each file in parallel, with the same C dialect the core uses.
"""

from __future__ import annotations

import os
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path


@dataclass
class CompileResult:
    ok: int
    failed: list[tuple[str, str]]
    command: list[str]

    @property
    def total(self) -> int:
        return self.ok + len(self.failed)


def _compile_one(
    path: Path, include_dirs: list[str], cc: str, workdir: Path
) -> tuple[str, str] | None:
    output = workdir / (path.stem + ".o")
    command = [
        cc,
        "-std=gnu11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fno-strict-aliasing",
        "-c",
        str(path),
        "-o",
        str(output),
    ]
    for directory in include_dirs:
        command += ["-I", directory]
    result = subprocess.run(
        command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
    )
    if result.returncode == 0:
        return None
    return (str(path), result.stdout)


def verify_compile(
    sources: list[str | os.PathLike[str]],
    include_dirs: list[str | os.PathLike[str]],
    *,
    cc: str = "gcc",
    jobs: int | None = None,
) -> CompileResult:
    paths = [Path(path) for path in sources]
    include = [str(Path(d).resolve()) for d in include_dirs]
    jobs = jobs or min(32, os.cpu_count() or 4)
    with tempfile.TemporaryDirectory(prefix="sab-recomp-verify-") as tmp:
        workdir = Path(tmp)
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(
                pool.map(
                    lambda p: _compile_one(p, include, cc, workdir),
                    paths,
                )
            )
    failures = [r for r in results if r is not None]
    return CompileResult(
        ok=len(paths) - len(failures),
        failed=failures,
        command=[cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror"],
    )
