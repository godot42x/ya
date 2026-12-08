#!/usr/bin/env python3
"""Verify that includes in build scripts and C++ sources match the tracked path *exactly*.

Git stores paths byte for byte, and a checkout reproduces that case. Windows and the default
macOS filesystem do not care, so a mismatch between an include string and the tracked name builds
happily on a developer machine and fails on a case-sensitive filesystem (Linux CI, a case-sensitive
APFS volume) with "file not found" pointing at a path that looks correct.

Two spellings are checked:

* `includes("...")` in xmake.lua scripts, resolved relative to the script.
* `#include "..."` / `#include <...>` in C++ sources. A quoted include is also tried relative to the
  including file; every include is tried against each module's `0_include` root. A name that matches
  a tracked file only when case is ignored is reported. Includes that resolve nowhere in the tracked
  tree (system, third-party, generated) are ignored.

A backslash in an include path is reported directly: MSVC accepts it, clang does not, so it cannot
build on macOS.

Run from anywhere: uv run python -m ya_tools.checks.check_include_case
Exit code 0 when every include resolves, 1 otherwise (each mismatch is printed).
"""

from __future__ import annotations

import posixpath
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

REPO = REPO_ROOT
INCLUDE = re.compile(r'includes\(\s*"([^"]+)"')
CPP_INCLUDE = re.compile(r"^\s*#\s*include\s*(?P<open>[<\"])(?P<name>[^>\"]+)[>\"]")
CPP_SUFFIXES = frozenset({".h", ".hpp", ".hxx", ".inl", ".c", ".cc", ".cpp", ".cxx", ".mm"})
CPP_SCAN_ROOTS = (
    "Engine/Source/",
    "Engine/Test/",
    "Engine/Shader/",
    "Engine/Plugins/reflects/",
    "Example/",
)


@dataclass(frozen=True)
class CppMismatch:
    source: str
    line: int
    include: str
    tracked_as: str


def tracked_paths() -> set[str]:
    out = launch.run(["git", "ls-files"], cwd=REPO, capture_output=True, text=True, check=True).stdout
    return set(out.splitlines())


def lua_scripts() -> list[Path]:
    out = launch.run(["git", "ls-files", "*.lua"], cwd=REPO, capture_output=True, text=True,
                         check=True).stdout
    # A path in the index is not a path on disk: an uncommitted deletion still
    # lists here, and reading it would fail the check with a traceback instead of
    # reporting what it found.
    return [REPO / p for p in out.splitlines() if (REPO / p).is_file()]


def public_roots(tracked: set[str]) -> list[str]:
    roots = set()
    for path in tracked:
        marker = "/0_include/"
        index = path.find(marker)
        if index < 0:
            if path.startswith("0_include/"):
                roots.add("")
            continue
        roots.add(path[:index] + "/0_include")
    return sorted(roots)


def cpp_sources(tracked: set[str]) -> list[str]:
    return sorted(
        path
        for path in tracked
        if path.endswith(tuple(CPP_SUFFIXES))
        and path.startswith(CPP_SCAN_ROOTS)
        and (REPO / path).is_file()
    )


def cpp_candidates(source: str, name: str, quoted: bool, roots: list[str]) -> list[str]:
    candidates: list[str] = []
    if quoted:
        resolved = posixpath.normpath(posixpath.join(posixpath.dirname(source), name))
        if resolved != ".." and not resolved.startswith("../"):
            candidates.append(resolved)
    for root in roots:
        candidates.append(f"{root}/{name}" if root else name)
    return candidates


def scan_cpp(
    text: str, source: str, tracked: set[str], lower: dict[str, str], roots: list[str]
) -> list[CppMismatch]:
    mismatches: list[CppMismatch] = []
    for number, line in enumerate(text.splitlines(), start=1):
        match = CPP_INCLUDE.match(line)
        if match is None:
            continue
        name = match.group("name").strip()
        if "\\" in name:
            mismatches.append(CppMismatch(source, number, name, "backslash is not a portable separator"))
            continue
        if name.startswith("/") or re.match(r"^[A-Za-z]:/", name):
            mismatches.append(CppMismatch(source, number, name, "absolute include path"))
            continue
        candidates = cpp_candidates(source, name, match.group("open") == '"', roots)
        if any(candidate in tracked for candidate in candidates):
            continue
        suggestion = next((lower[candidate.lower()] for candidate in candidates if candidate.lower() in lower), "")
        if suggestion:
            mismatches.append(CppMismatch(source, number, name, suggestion))
    return mismatches


def cpp_mismatches(tracked: set[str]) -> list[CppMismatch]:
    lower = {path.lower(): path for path in tracked}
    roots = public_roots(tracked)
    found: list[CppMismatch] = []
    for source in cpp_sources(tracked):
        text = (REPO / source).read_text(encoding="utf-8", errors="replace")
        found.extend(scan_cpp(text, source, tracked, lower, roots))
    return found


def self_test() -> int:
    tracked = {
        "Engine/Source/Framework/Core/0_include/Core/Log.h",
        "Engine/Source/Framework/RHI/0_include/RHI/Core/RenderPass.h",
        "Engine/Test/Source/Windowed/GLTest.cpp",
        "Engine/Test/Source/Support/GLTestSupport.h",
    }
    lower = {path.lower(): path for path in tracked}
    roots = public_roots(tracked)
    cases = (
        ("relative-exact", "Engine/Test/Source/Windowed/GLTest.cpp",
         '#include "../Support/GLTestSupport.h"\n', 0),
        ("relative-case", "Engine/Test/Source/Windowed/GLTest.cpp",
         '#include "../Support/glTestSupport.h"\n', 1),
        ("public-exact", "Engine/Test/Source/Windowed/GLTest.cpp",
         "#include <Core/Log.h>\n", 0),
        ("public-case", "Engine/Test/Source/Windowed/GLTest.cpp",
         "#include <core/log.h>\n", 1),
        ("unknown-system", "Engine/Test/Source/Windowed/GLTest.cpp",
         "#include <vector>\n", 0),
        ("backslash", "Engine/Test/Source/Windowed/GLTest.cpp",
         '#include "..\\Support\\GLTestSupport.h"\n', 1),
        ("absolute", "Engine/Test/Source/Windowed/GLTest.cpp",
         '#include "C:/Users/someone/GLTestSupport.h"\n', 1),
        ("commented", "Engine/Test/Source/Windowed/GLTest.cpp",
         '// #include "missing.h"\n', 0),
    )
    problems = []
    for name, source, text, expected in cases:
        found = scan_cpp(text, source, tracked, lower, roots)
        if len(found) != expected:
            problems.append(f"{name}: expected {expected} finding(s), got {len(found)}")
    for problem in problems:
        print(f"include-case self-test: {problem}", file=sys.stderr)
    if problems:
        return 1
    print(f"include-case self-test: {len(cases)} cases passed")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()

    tracked = tracked_paths()
    missing: list[tuple[str, str, str]] = []
    for script in lua_scripts():
        for target in INCLUDE.findall(script.read_text(encoding="utf-8")):
            resolved = (script.parent / target).resolve()
            try:
                relative = resolved.relative_to(REPO).as_posix()
            except ValueError:
                continue  # outside the repository: not ours to check
            if resolved.is_dir():
                continue  # includes("./dir") is legal; the directory records no case to compare
            if relative not in tracked:
                # a close match (only case differs) is the interesting failure
                lower = {p.lower(): p for p in tracked}
                suggestion = lower.get(relative.lower(), "")
                missing.append((script.relative_to(REPO).as_posix(), target, suggestion))

    for script, target, suggestion in missing:
        print(f"MISMATCH {script}: includes(\"{target}\")")
        if suggestion:
            print(f"         tracked as: {suggestion}")
        else:
            print("         not tracked at all")
    cpp = cpp_mismatches(tracked)
    for mismatch in cpp:
        print(f"MISMATCH {mismatch.source}:{mismatch.line}: #include \"{mismatch.include}\"")
        print(f"         {mismatch.tracked_as}")
    if missing or cpp:
        print(f"\n{len(missing) + len(cpp)} include(s) do not match the tracked path (a case-sensitive "
              f"checkout would fail)")
        return 1
    print(f"include case: ok ({len(lua_scripts())} scripts, {len(cpp_sources(tracked))} C++ sources)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
