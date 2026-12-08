#!/usr/bin/env python3
"""Reject OS-only headers and calls that escaped a platform guard.

The failure mode is asymmetric and therefore easy to miss: `<windows.h>` is
available on the Windows machine that introduced it, and `<unistd.h>` is
available on the macOS machine. The other platform only finds out at compile
time. This check asks a weaker question than the compiler, but one it can ask
on every commit: is the platform-only spelling inside *some* platform branch?

Files under `Framework/Core/Os/`, files named `*_win32.*`, `*_posix.*`,
`*_apple.*`, `*Platform.*`, and the execinfo stack-trace backend are the seam;
they may use the platform spelling directly. A deliberate exception elsewhere
must say why on the offending line:

    #include <windows.h>  // platform-boundary-waiver: this TU is the Win32 seam

This check does not replace a macOS build. It catches missing guards, not an
API that exists on both platforms with different behavior.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_platform_boundary [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_platform_boundary --self-test
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path, PurePosixPath

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

SCAN_ROOTS = ("Engine/", "Example/")
VENDORED = ("Engine/ThirdParty/",)
SUFFIXES = frozenset({".h", ".hpp", ".c", ".cc", ".cpp", ".mm"})

WINDOWS_HEADER = re.compile(
    r"^\s*#\s*include\s*[<\"](?:windows|winsock2|ws2tcpip|psapi|dbghelp|"
    r"process|shlobj|shellapi|dwmapi|tchar)\.h[>\"]",
    re.IGNORECASE,
)
POSIX_HEADER = re.compile(
    r"^\s*#\s*include\s*[<\"](?:(?:unistd|pthread|dlfcn|execinfo|semaphore|"
    r"spawn|libgen)\.h|(?:sys|arpa|netinet|mach)/[^>\"]+)[>\"]",
    re.IGNORECASE,
)
APPLE_HEADER = re.compile(
    r"^\s*#\s*include\s*[<\"](?:(?:CoreFoundation|Cocoa|Foundation|Metal)/[^>\"]+|"
    r"TargetConditionals\.h)[>\"]",
    re.IGNORECASE,
)
WINDOWS_API = re.compile(
    r"\b(?:_aligned_malloc|_aligned_free|GetModuleHandle[AW]?|LoadLibrary[AW]?|"
    r"GetProcAddress|CreateFile[AW]?|GetLastError|SetLastError|CloseHandle|"
    r"WaitForSingleObject|OutputDebugString[AW]?|MultiByteToWideChar|"
    r"WideCharToMultiByte|GetModuleFileName[AW]?|GetSystemInfo|"
    r"GetLogicalProcessorInformation|GetSystemTimes|GetProcessMemoryInfo)\s*\("
    r"|\b(?:DWORD|HANDLE|HMODULE|HWND|HINSTANCE|LPCWSTR|LPWSTR|WINAPI)\b"
)
POSIX_API = re.compile(
    r"\b(?:posix_memalign|mmap|munmap|fork|execv|execve|dlopen|dlsym|"
    r"pthread_create|pthread_mutex_lock|pthread_mutex_unlock|getpid|usleep|"
    r"nanosleep|sysconf|readlink|pipe|unlink)\s*\("
)
PLATFORM_GUARD = re.compile(
    r"_WIN32|_WIN64|WIN32|_MSC_VER|__APPLE__|__linux__|__unix__|__posix__|"
    r"__EMSCRIPTEN__|__MACH__|__ANDROID__",
    re.IGNORECASE,
)
DIRECTIVE = re.compile(r"^\s*#\s*([A-Za-z_]+)\b(.*)$")
WAIVER = "platform-boundary-waiver:"


@dataclass(frozen=True)
class Finding:
    path: str
    line: int
    column: int
    token: str


@dataclass
class _Frame:
    condition: str
    platform: bool


def _strip_comments(line: str, in_block: bool) -> tuple[str, bool]:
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


def _platform_condition(condition: str) -> bool:
    return PLATFORM_GUARD.search(condition) is not None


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
                stack.append(_Frame(condition, _platform_condition(condition)))
                continue
            if kind == "elif":
                if stack:
                    stack[-1] = _Frame(rest, _platform_condition(rest))
                continue
            if kind == "else":
                # Keep the parent condition: an #else of a platform guard is
                # still a platform-specific branch, which is all this check asks.
                if stack:
                    stack[-1] = _Frame(stack[-1].condition, stack[-1].platform)
                continue
            if kind == "endif":
                if stack:
                    stack.pop()
                continue
            if kind != "include":
                continue

        allowed = any(frame.platform for frame in stack)
        if allowed:
            continue

        match = None
        if directive is not None:
            for pattern in (WINDOWS_HEADER, POSIX_HEADER, APPLE_HEADER):
                match = pattern.search(clean)
                if match is not None:
                    break
        else:
            match = WINDOWS_API.search(clean) or POSIX_API.search(clean)
        if match is None:
            continue

        token = match.group(0).strip()
        if WAIVER in raw:
            reason = raw.split(WAIVER, 1)[1].strip()
            if reason:
                waivers.append(f"{path}:{number}  {reason}")
                continue
        findings.append(Finding(path, number, match.start() + 1, token))
    return findings, waivers


def is_seam(path: str) -> bool:
    normalized = path.replace("\\", "/")
    if "/Core/Os/" in normalized:
        return True
    name = PurePosixPath(normalized).name
    if re.search(r"_(?:win32|windows|posix|unix|apple|macos|linux)\.", name, re.IGNORECASE):
        return True
    if re.search(r"(?:Platform|Execinfo)\.", name, re.IGNORECASE):
        return True
    # Engine/Plugins is vendored sample code; reflects is ours and stays checked.
    if normalized.startswith("Engine/Plugins/") and not normalized.startswith("Engine/Plugins/reflects/"):
        return True
    return False


def report(findings: list[Finding], waivers: list[str]) -> int:
    for waiver in waivers:
        print(f"[platform-boundary] waiver  {waiver}")
    if not findings:
        print("[platform-boundary] no OS-only headers or calls outside a platform guard")
        return 0
    print("[platform-boundary] these names only exist on one desktop OS:", file=sys.stderr)
    for finding in findings:
        print(f"  {finding.path}:{finding.line}:{finding.column}  {finding.token}",
              file=sys.stderr)
    print(
        "\n  Put the include/call inside `#if defined(_WIN32)` / `#elif defined(__APPLE__)`,\n"
        "  move it into Framework/Core/Os/, or say why this site is the seam:\n"
        f"      {WAIVER} <reason>",
        file=sys.stderr,
    )
    return 1


SELF_TEST_CASES: tuple[tuple[str, str, int, int], ...] = (
    ("bad-windows-header", "#include <windows.h>\n", 1, 0),
    ("good-windows-header", "#if defined(_WIN32)\n#include <windows.h>\n#endif\n", 0, 0),
    ("bad-posix-header", "#include <unistd.h>\n", 1, 0),
    ("good-posix-header", "#if !defined(_WIN32)\n#include <unistd.h>\n#endif\n", 0, 0),
    ("bad-apple-header", "#include <mach/mach.h>\n", 1, 0),
    ("good-apple-header", "#if defined(__APPLE__)\n#include <mach/mach.h>\n#endif\n", 0, 0),
    ("bad-windows-api", "void* p = ::_aligned_malloc(16, 16);\n", 1, 0),
    ("good-windows-api", "#if defined(_WIN32)\nvoid* p = ::_aligned_malloc(16, 16);\n#endif\n", 0, 0),
    ("bad-posix-api", "posix_memalign(&p, 16, 16);\n", 1, 0),
    ("good-posix-api", "#if !defined(_WIN32)\nposix_memalign(&p, 16, 16);\n#endif\n", 0, 0),
    ("bad-arch-only", "#if defined(__aarch64__)\nvoid* p = ::_aligned_malloc(16, 16);\n#endif\n", 1, 0),
    ("good-waiver", "#include <windows.h>  " + WAIVER + " Win32 seam\n", 0, 1),
    ("bad-empty-waiver", "#include <windows.h>  " + WAIVER + "\n", 1, 0),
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
    seam_cases = (
        ("Engine/Source/Framework/Core/Os/File.cpp", True),
        ("Engine/Source/Framework/GUI/Host/GUIWindowChromePlatform.h", True),
        ("Engine/Source/Framework/Core/StackTrace.Execinfo.cpp", True),
        ("Engine/Plugins/reflects/core/src/meta_value.cpp", False),
        ("Engine/Source/Framework/Core/FatalSignalHandler.cpp", False),
    )
    for path, expected in seam_cases:
        if is_seam(path) != expected:
            problems.append(f"seam: {path} expected {expected}, got {not expected}")
    if problems:
        for problem in problems:
            print(f"[platform-boundary] self-test: {problem}", file=sys.stderr)
        return 1
    print(f"[platform-boundary] self-test: {len(SELF_TEST_CASES)} cases passed")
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
        print(f"[platform-boundary] no such root: {args.root}", file=sys.stderr)
        return 1

    result = launch.probe(["git", "-C", str(args.root), "ls-files", "-z"])
    if result.returncode != 0:
        print(f"[platform-boundary] git ls-files failed: {result.stderr.strip()}", file=sys.stderr)
        return 1
    findings: list[Finding] = []
    waivers: list[str] = []
    for path in (entry for entry in result.stdout.split("\0") if entry):
        if not path.startswith(SCAN_ROOTS) or path.startswith(VENDORED):
            continue
        if Path(path).suffix.lower() not in SUFFIXES or is_seam(path):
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
