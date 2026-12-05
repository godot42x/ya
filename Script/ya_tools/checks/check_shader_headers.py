#!/usr/bin/env python3
"""Generated shader headers must not lag their sources.

WHY THIS IS A GATE AND NOT JUST A BUILD RULE

The xmake rule runs the generator on every prepare, and the generator skips a
file only when every output the last run wrote is still on disk and the sources
have not moved since. That fixes the build, but it cannot prove the build ran:
a checkout that was never built after a shader edit carries headers describing a
previous definition of a struct, and the compiler then reports a missing member
in C++ that was edited correctly. This row asks the generator the same question
the build asks, so such a tree fails as STALE with the command that fixes it.

WHAT THE QUESTION IS

The generator records, after its ownership pass, exactly which files it wrote
for each input (and an empty list for a shader that owns nothing, whose header
it deliberately does not write). This row replays that record: a source newer
than the record, a file the record does not name, or a recorded file that has
since disappeared is stale. A glob here would disagree with the build about
group membership; a re-derivation would disagree about which headers are owed.
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

SHADER_ROOT = REPO_ROOT / "Engine" / "Shader"
SLANG_ROOT = SHADER_ROOT / "Slang"
GENERATED = SLANG_ROOT / "Generated"
GENERATOR = SHADER_ROOT / "slang_gen_header.py"
META = GENERATED / "meta"


def recorded_groups() -> list[tuple[str, Path, Path, list[Path]]]:
    """(label, header root, meta root, files) for every group the build recorded."""
    groups: list[tuple[str, Path, Path, list[Path]]] = []
    for manifest in sorted(META.rglob("*.files")):
        label = manifest.stem
        meta_root = manifest.parent
        header_root = (GENERATED / "0_include" / "Common") if meta_root.name == "Common" else (GENERATED / "0_include")
        files = [REPO_ROOT / line.strip() for line in manifest.read_text(encoding="utf-8").splitlines() if line.strip()]
        groups.append((label, header_root, meta_root, files))
    return groups


def run_check(label: str, output_root: Path, meta_root: Path, files: list[Path]) -> int:
    if not files:
        return 0
    command = [
        sys.executable, str(GENERATOR), "--check",
        "--output-dir", str(output_root),
        "--meta-dir", str(meta_root),
        "--record-outputs", str(meta_root / f"{label}.outputs"),
        "--include-dir", str(SLANG_ROOT),
        "--slang-root", str(SLANG_ROOT),
        *(str(path) for path in files),
    ]
    result = launch.run(command, cwd=REPO_ROOT, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        for line in result.stdout.splitlines():
            if line.startswith("[slang-gen] stale:"):
                print(f"[shader-headers] {label}: {line.split('stale:', 1)[1].strip()}")
    return result.returncode


def check() -> int:
    groups = recorded_groups()
    if not groups:
        print("[shader-headers] no group record under Engine/Shader/Slang/Generated/meta")
        print("[shader-headers] build once (./ya b ya-rhi) to record what the build generates")
        return 1
    worst = 0
    for label, output_root, meta_root, files in groups:
        worst = max(worst, run_check(label, output_root, meta_root, files))
    if worst == 0:
        print(f"[shader-headers] {len(groups)} group(s), every recorded header is current")
    return 1 if worst else 0


def self_test() -> int:
    """Prove the checker both ways against a temp tree, with no shader compiler involved."""
    failures = 0

    def case(name: str, setup: str, expected: int) -> None:
        nonlocal failures
        # The generator keys its record by a path relative to the repository, so a temp
        # root outside it cannot be keyed at all (Windows puts it on another drive).
        # The self-test therefore runs inside the tree and cleans up after itself.
        scratch = REPO_ROOT / "build" / "shader-headers-selftest"
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as temp:
            root = Path(temp)
            source = root / "Fake.slang"
            source.write_text("// fake shader\n", encoding="utf-8")
            header = root / "Fake.slang.h"
            header.write_text("// generated\n", encoding="utf-8")
            record = root / f"{name}.outputs"
            generated_at = time.time() + 10  # a record is always newer than what it wrote
            # The generator records resolved paths (a temp dir sits behind a symlink on macOS).
            # The generator keys the record with repo-relative posix paths; a resolved
            # Windows path is neither, so the entry would never be found again.
            def key(p: Path) -> str:
                try:
                    return p.resolve().relative_to(REPO_ROOT).as_posix()
                except ValueError:
                    return p.resolve().as_posix()

            outputs = {key(source): [key(header)]}
            if setup == "missing_output":
                header.unlink()
            elif setup == "no_header_owed":
                outputs = {key(source): []}
            elif setup == "source_newer":
                import os
                os.utime(source, (generated_at + 10, generated_at + 10))
            if setup != "no_record":
                record.write_text(json.dumps({"generatedAt": generated_at, "outputs": outputs}), encoding="utf-8")
            code = run_check(name, root, root, [source])
            ok = (code != 0) == (expected != 0)
            failures += 0 if ok else 1
            print(f"  [{'ok' if ok else 'FAIL'}] {name}: exit={code}")

    print("self-test: the same check over derived trees")
    case("current", "current", 0)
    case("no header owed", "no_header_owed", 0)
    case("recorded header gone", "missing_output", 1)
    case("source newer than record", "source_newer", 1)
    case("no record at all", "no_record", 1)
    print(f"self-test: {'ok' if not failures else f'{failures} case(s) disagreed'}")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--self-test", action="store_true", help="Prove the checker against derived trees.")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    return check()


if __name__ == "__main__":
    raise SystemExit(main())
