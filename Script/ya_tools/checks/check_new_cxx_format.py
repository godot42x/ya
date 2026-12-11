#!/usr/bin/env python3
"""New C/C++ source and header files must already be in the repository's clang-format style.

Why: a new file is the one place a whole-file format cannot be confused with
unrelated edits. Committing one in hand-written style makes the next edit pay a
formatting diff, so this hook asks only about ADDED C/C++ paths -- sources,
headers, inline fragments and module interfaces -- and compares the staged blob,
the bytes that will actually commit, not the worktree copy, which may carry a
partially staged edit.

Existing files are left alone: their style is the style they already have, and
reformatting them wholesale is the churn this check exists to prevent.

The commit hook fails with the exact fix; --no-verify remains the documented
escape.

Usage:
    python -m ya_tools.checks.check_new_cxx_format
    python -m ya_tools.checks.check_new_cxx_format --self-test
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile
from pathlib import Path

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

#: Every suffix clang-format formats as C/C++. A new file in any of these is judged;
#: scripts, shaders, data and documents are not.
SOURCE_SUFFIXES = frozenset({
    ".c", ".cc", ".cpp", ".cxx", ".m", ".mm",
    ".h", ".hh", ".hpp", ".hxx", ".inl", ".ipp", ".tpp",
    ".cppm", ".ixx", ".mpp",
})


def git(*args: str) -> bytes:
    completed = launch.run(["git", *args], cwd=REPO_ROOT, capture_output=True, check=False)
    if completed.returncode != 0:
        raise SystemExit(f"format gate: git {' '.join(args)} failed: {completed.stderr.decode('utf-8', 'replace')}")
    return completed.stdout


def clang_format_binary() -> str | None:
    configured = os.environ.get("CLANG_FORMAT")
    if configured:
        return configured if Path(configured).is_file() else None
    return shutil.which("clang-format")


def is_source_file(path: str) -> bool:
    return Path(path).suffix.lower() in SOURCE_SUFFIXES


def format_text(binary: str, assumed_path: str, text: bytes) -> bytes:
    completed = launch.run([binary, f"--assume-filename={assumed_path}"],
                           cwd=REPO_ROOT, input=text, capture_output=True, check=False)
    if completed.returncode != 0:
        raise RuntimeError(completed.stderr.decode("utf-8", "replace").strip() or "clang-format failed")
    return completed.stdout


def added_source_files() -> list[str]:
    out = git("diff", "--cached", "--name-only", "--diff-filter=A")
    return [line for line in out.decode("utf-8", "replace").splitlines() if is_source_file(line)]


def check() -> int:
    paths = added_source_files()
    if not paths:
        print("format gate: no newly added C/C++ files")
        return 0

    binary = clang_format_binary()
    if binary is None:
        print("format gate: clang-format is not on PATH (set CLANG_FORMAT to its path)", file=sys.stderr)
        print("format gate: install it, or use --no-verify knowing this check did not run", file=sys.stderr)
        return 2

    failures: list[tuple[str, str]] = []
    for path in paths:
        staged = git("show", f":{path}")
        try:
            formatted = format_text(binary, path, staged)
        except RuntimeError as error:
            failures.append((path, str(error)))
            continue
        if formatted != staged:
            failures.append((path, "not clang-format clean"))

    if not failures:
        print(f"format gate: {len(paths)} newly added C/C++ file(s) are clang-format clean")
        return 0

    for path, reason in failures:
        print(f"format gate: {path}: {reason}", file=sys.stderr)
        print(f"  fix: clang-format -i {path} && git add {path}", file=sys.stderr)
    return 1


def self_test() -> int:
    failures = 0
    for suffix in sorted(SOURCE_SUFFIXES):
        if not is_source_file("probe" + suffix):
            print(f"FAIL self-test: {suffix} is not recognised as a C/C++ suffix")
            failures += 1
    for other in ("probe.lua", "probe.py", "probe.json", "probe.slang", "probe.vert"):
        if is_source_file(other):
            print(f"FAIL self-test: {other} must not be judged")
            failures += 1
    if failures:
        return 1
    print(f"ok   self-test: all {len(SOURCE_SUFFIXES)} C/C++ suffixes are covered")

    binary = clang_format_binary()
    if binary is None:
        print("FAIL self-test: clang-format is not on PATH")
        return 1

    for suffix in (".cpp", ".h"):
        with tempfile.NamedTemporaryFile("w", suffix=suffix, dir=REPO_ROOT, delete=False, encoding="utf-8") as probe:
            probe.write("int main(){return 0;}\n")
            assumed = str(Path(probe.name).relative_to(REPO_ROOT))
        try:
            raw = Path(probe.name).read_bytes()
            formatted = format_text(binary, assumed, raw)
            if formatted == raw:
                print(f"FAIL self-test: a misformatted {suffix} file came back unchanged")
                return 1
            if format_text(binary, assumed, formatted) != formatted:
                print(f"FAIL self-test: formatted {suffix} output is not a fixed point")
                return 1
        finally:
            Path(probe.name).unlink(missing_ok=True)
    print("ok   self-test: misformatted input changes, formatted output is stable")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    return self_test() if args.self_test else check()


if __name__ == "__main__":
    sys.exit(main())
