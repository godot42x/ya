#!/usr/bin/env python3
"""Reject hand-written text tables for enums the reflection registry already names.

The rule: a reflected enum has exactly one spelling, the one YA_REFLECT_ENUM_VALUE
registered. A switch that maps the same enum to string literals is a second source of
truth - it drifts as soon as a value is added, and automation/config then disagree with
the registry and with each other. `EAntiAliasing` shipped exactly that way: an enum, a
`toString` switch and a `tryParse...` switch, all three kept by hand.

What is flagged, for each enum declared with YA_REFLECT_ENUM_BEGIN:

  * `case <Enum>::<Value>: return "..."` (or `out = "..."`) - a name table;
  * a hand-written `bool tryParse<Enum>(std::string_view, <Enum>&)` parser.

The fix is `ya::reflection::enumText` / `ya::reflection::tryEnumFromText` from
`Core/Reflection/EnumText.h`. A place that really must keep its own spelling (a debug
dump with a published format, say) says so on the spot:

    // enum-text-waiver: runtime diagnostics dump; the document format is integers

and the waiver is checked to lie within the five lines above the table.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_reflected_enum_text [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_reflected_enum_text --self-test
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

SCANNED_SUFFIXES = (".h", ".hpp", ".cpp")
SCANNED_ROOTS = ("Engine/Source/",)
WAIVER = "enum-text-waiver:"
WAIVER_LOOKBACK = 5

ENUM_BEGIN = re.compile(r"YA_REFLECT_ENUM_BEGIN\(\s*([\w:]+)\s*\)")


def reflected_enums(root: Path, paths: list[str]) -> set[str]:
    names: set[str] = set()
    for rel in paths:
        if not rel.endswith(SCANNED_SUFFIXES):
            continue
        try:
            text = (root / rel).read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for match in ENUM_BEGIN.finditer(text):
            names.add(match.group(1).split("::")[-1])
    return names


def table_pattern(enum_name: str) -> re.Pattern[str]:
    return re.compile(
        r"case\s+(?:\w+::)*" + re.escape(enum_name) + r"::\w+\s*:\s*"
        r"(?:\n\s*)?(?:return|out\s*=)\s*\""
    )


def parse_pattern(enum_name: str) -> re.Pattern[str]:
    return re.compile(r"\bbool\s+tryParse" + re.escape(enum_name) + r"\s*\(")


def waived(lines: list[str], index: int) -> bool:
    start = max(0, index - WAIVER_LOOKBACK)
    return any(WAIVER in line for line in lines[start : index + 1])


def scan_source(rel: str, text: str, enums: set[str]) -> list[str]:
    problems: list[str] = []
    lines = text.splitlines()
    for enum_name in sorted(enums):
        for pattern in (table_pattern(enum_name), parse_pattern(enum_name)):
            for match in pattern.finditer(text):
                index = text[: match.start()].count("\n")
                if waived(lines, index):
                    continue
                problems.append(
                    f"{rel}:{index + 1}: hand-written text table for reflected enum {enum_name}"
                )
    return problems


def tracked_paths(root: Path) -> list[str]:
    result = launch.probe(
        ["git", "-C", str(root), "ls-files", "-z"],
        check=True,
        capture_output=True,
    )
    return [p for p in result.stdout.split("\0") if p]


def self_test() -> int:
    # Two-way, per the house rule: a checker nobody has seen go red is not a checker.
    enums = {"EDemo"}
    bad = (
        "const char* toString(EDemo v)\n"
        "{\n"
        "    switch (v)\n"
        "    {\n"
        "    case EDemo::A: return \"a\";\n"
        "    }\n"
        "    return \"\";\n"
        "}\n"
    )
    waived_bad = (
        "// enum-text-waiver: published dump format\n"
        "const char* name(EDemo v)\n"
        "{\n"
        "    switch (v)\n"
        "    {\n"
        "    case EDemo::A: return \"a\";\n"
        "    }\n"
        "    return \"\";\n"
        "}\n"
    )
    good = (
        "const char* name(EDemo v)\n"
        "{\n"
        "    return ya::reflection::enumText(v).data();\n"
        "}\n"
    )
    cases = (
        ("known-bad", bad, 1),
        ("waived-bad", waived_bad, 0),
        ("known-good", good, 0),
    )
    failures = 0
    for label, source, expected in cases:
        found = len(scan_source("selftest.cpp", source, enums))
        ok = found == expected
        print(f"{label}: {'ok' if ok else 'WRONG'} (found {found}, expected {expected})")
        if not ok:
            failures += 1
    return 0 if failures == 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    paths = [p for p in tracked_paths(args.root) if p.startswith(SCANNED_ROOTS) and p.endswith(SCANNED_SUFFIXES)]
    enums = reflected_enums(args.root, paths)
    problems: list[str] = []
    for rel in paths:
        try:
            text = (args.root / rel).read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        problems.extend(scan_source(rel, text, enums))

    for problem in problems:
        print(problem)
    if problems:
        print(
            f"\n{len(problems)} hand-written enum text table(s). Use ya::reflection::enumText /"
            " tryEnumFromText (Core/Reflection/EnumText.h), or waive the spot with"
            " '// enum-text-waiver: <reason>'."
        )
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

