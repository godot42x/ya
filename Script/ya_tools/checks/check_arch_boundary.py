#!/usr/bin/env python3
"""Reject x86-only intrinsics that escaped an x86 guard.

`_mm_pause`, `__builtin_ia32_pause` and the `<*intrin.h>` headers compile on
MSVC/x64 and on Intel Macs, so a missing architecture guard is invisible on the
machine that introduced it. The same tree then fails on Apple Silicon, where the
intrinsic does not exist. The guard has to name the architecture, not just the
compiler: `#if defined(_MSC_VER)` is not an x86 guard.

A deliberate exception must say why on the offending line:

    __builtin_ia32_pause();  // arch-boundary-waiver: emulator implements the x86 ISA

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_arch_boundary [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_arch_boundary --self-test
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

SCAN_ROOTS = ("Engine/", "Example/")
VENDORED = ("Engine/ThirdParty/",)
SUFFIXES = frozenset({".h", ".hpp", ".c", ".cc", ".cpp", ".mm"})

X86_GUARD = re.compile(
    r"__x86_64__|__amd64__|__i386__|__i686__|_M_X64|_M_IX86|_M_AMD64",
    re.IGNORECASE,
)
X86_INTRINSIC = re.compile(
    r"\b(?:__builtin_ia32_[A-Za-z0-9_]+|_mm_[A-Za-z0-9_]+|"
    r"_mm256_[A-Za-z0-9_]+|_mm512_[A-Za-z0-9_]+|__m(?:128|256|512)[a-z]?)\b"
)
X86_HEADER = re.compile(
    r"^\s*#\s*include\s*[<\"](?:immintrin|xmmintrin|emmintrin|smmintrin|"
    r"avxintrin|avx2intrin|avx512fintrin)\.h[>\"]",
    re.IGNORECASE,
)
DIRECTIVE = re.compile(r"^\s*#\s*([A-Za-z_]+)\b(.*)$")
WAIVER = "arch-boundary-waiver:"


@dataclass(frozen=True)
class Finding:
    path: str
    line: int
    column: int
    token: str


@dataclass
class _Frame:
    condition: str
    x86: bool


def _strip_comments(line: str, in_block: bool) -> tuple[str, bool]:
    """Remove comments while keeping string literals good enough for a token scan."""
    out: list[str] = []
    index = 0
    while index < len(line):
        if in_block:
            end = line.find("*/", index)
            if end < 0:
                return "".join(out), True
            index = end + 2
            in_block = False
            continue
        if line.startswith("//", index):
            break
        if line.startswith("/*", index):
            in_block = True
            index += 2
            continue
        out.append(line[index])
        index += 1
    return "".join(out), in_block


def _condition_x86(condition: str) -> bool:
    return X86_GUARD.search(condition) is not None


def scan_text(text: str, path: str) -> tuple[list[Finding], list[str]]:
    findings: list[Finding] = []
    waivers: list[str] = []
    stack: list[_Frame] = []
    in_block = False
    for number, raw in enumerate(text.splitlines(), start=1):
        clean, in_block = _strip_comments(raw, in_block)
        directive = DIRECTIVE.match(clean)
        if directive is not None:
            kind = directive.group(1).lower()
            rest = directive.group(2).strip()
            if kind in ("if", "ifdef", "ifndef"):
                condition = rest if kind == "if" else (
                    f"defined({rest})" if kind == "ifdef" else f"!defined({rest})"
                )
                stack.append(_Frame(condition, _condition_x86(condition)))
                continue
            if kind == "elif":
                if stack:
                    stack[-1] = _Frame(rest, _condition_x86(rest))
                continue
            if kind == "else":
                if stack:
                    stack[-1] = _Frame("else", False)
                continue
            if kind == "endif":
                if stack:
                    stack.pop()
                continue
            if kind != "include":
                continue

        allowed = any(frame.x86 for frame in stack)
        match = X86_HEADER.search(clean) if directive is not None else None
        if match is None:
            match = X86_INTRINSIC.search(clean)
        if match is None or allowed:
            continue

        token = match.group(0)
        if WAIVER in raw:
            reason = raw.split(WAIVER, 1)[1].strip()
            if reason:
                waivers.append(f"{path}:{number}  {reason}")
                continue
        findings.append(Finding(path, number, match.start() + 1, token))
    return findings, waivers


def report(findings: list[Finding], waivers: list[str]) -> int:
    for waiver in waivers:
        print(f"[arch-boundary] waiver  {waiver}")
    if not findings:
        print("[arch-boundary] no x86 intrinsics outside an x86 guard")
        return 0
    print("[arch-boundary] these x86-only names are compiled on every architecture:",
          file=sys.stderr)
    for finding in findings:
        print(f"  {finding.path}:{finding.line}:{finding.column}  {finding.token}",
              file=sys.stderr)
    print(
        "\n  Guard them with the architecture, not just the compiler:\n"
        "      #if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)\n"
        f"  Or say why the exception is portable:\n"
        f"      {WAIVER} <reason>",
        file=sys.stderr,
    )
    return 1


SELF_TEST_CASES: tuple[tuple[str, str, int, int], ...] = (
    ("bad-plain", "__builtin_ia32_pause();\n", 1, 0),
    ("good-x86", "#if defined(__x86_64__)\n__builtin_ia32_pause();\n#endif\n", 0, 0),
    ("good-msvc-nested", "#if defined(_MSC_VER)\n#if defined(_M_X64)\n::_mm_pause();\n#endif\n#endif\n", 0, 0),
    ("bad-compiler-only", "#if defined(_MSC_VER)\n::_mm_pause();\n#endif\n", 1, 0),
    ("good-either", "#if defined(__x86_64__) || defined(__i386__)\n__builtin_ia32_pause();\n#endif\n", 0, 0),
    ("bad-arm", "#if defined(__aarch64__)\n__builtin_ia32_pause();\n#endif\n", 1, 0),
    ("good-header", "#if defined(__x86_64__)\n#include <immintrin.h>\n#endif\n", 0, 0),
    ("bad-header", "#include <immintrin.h>\n", 1, 0),
    ("good-waiver", "__builtin_ia32_pause();  " + WAIVER + " x86 emulator\n", 0, 1),
    ("bad-empty-waiver", "__builtin_ia32_pause();  " + WAIVER + "\n", 1, 0),
    ("good-comment", "// __builtin_ia32_pause() is x86-only\n", 0, 0),
)


def self_test() -> int:
    problems: list[str] = []
    for name, source, expected_findings, expected_waivers in SELF_TEST_CASES:
        findings, waivers = scan_text(source, name)
        if len(findings) != expected_findings or len(waivers) != expected_waivers:
            problems.append(
                f"{name}: expected {expected_findings} finding(s) / "
                f"{expected_waivers} waiver(s), got {len(findings)} / {len(waivers)}"
            )
    if problems:
        for problem in problems:
            print(f"[arch-boundary] self-test: {problem}", file=sys.stderr)
        return 1
    print(f"[arch-boundary] self-test: {len(SELF_TEST_CASES)} cases passed")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT,
                        help="workspace root (default: this checkout)")
    parser.add_argument("--self-test", action="store_true",
                        help="run the known-bad/known-good fixtures and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if not args.root.is_dir():
        print(f"[arch-boundary] no such root: {args.root}", file=sys.stderr)
        return 1

    result = launch.probe(["git", "-C", str(args.root), "ls-files", "-z"])
    if result.returncode != 0:
        print(f"[arch-boundary] git ls-files failed: {result.stderr.strip()}", file=sys.stderr)
        return 1
    findings: list[Finding] = []
    waivers: list[str] = []
    for path in (entry for entry in result.stdout.split("\0") if entry):
        if not path.startswith(SCAN_ROOTS) or path.startswith(VENDORED):
            continue
        if Path(path).suffix.lower() not in SUFFIXES:
            continue
        source = args.root / path
        if not source.is_file():
            continue
        text = source.read_text(encoding="utf-8", errors="replace")
        file_findings, file_waivers = scan_text(text, path)
        findings += file_findings
        waivers += file_waivers
    return report(findings, waivers)


if __name__ == "__main__":
    sys.exit(main())
