#!/usr/bin/env python3
"""Reject Windows console broadcasts written as process control.

On Windows CPython, `os.kill(pid, 0)` and `os.kill(pid, 1)` neither probe nor terminate:
they call GenerateConsoleCtrlEvent(CTRL_C_EVENT / CTRL_BREAK_EVENT, pid), which broadcasts
Ctrl+C / Ctrl+Break to every process in the target's console process group. Tooling starts
its children with Popen, so the child shares the tool's console, and the "probe" interrupts
the caller -- a dsh turn that ran `os.kill(child.pid, 0)` ended itself. Calling
GenerateConsoleCtrlEvent, or passing CTRL_C_EVENT / CTRL_BREAK_EVENT to any call, has the
same effect.

The one legal liveness probe is `ya_tools.processes.pid_alive`. Signals >= 2 are allowed:
on Windows os.kill turns those into TerminateProcess, which is a termination, not a
broadcast.

A deliberate exception must say why on the offending line:

    os.kill(pid, 0)  # windows-console-waiver: reproduces the broadcast on an isolated console

The waiver is fail-closed: the reason must be non-empty, and every waiver is printed on
every run, green or red.

Exit 0 when clean, 1 when a tracked Python file (outside vendored subtrees) broadcasts.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_windows_console [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_windows_console --self-test
"""

from __future__ import annotations

import argparse
import ast
import sys
import warnings
from dataclasses import dataclass
from pathlib import Path

from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.paths import REPO_ROOT  # the one path authority

#: Roots whose Python is somebody else's code.
VENDORED = ("Engine/ThirdParty/", "Engine/Plugins/")

WAIVER = "# windows-console-waiver:"
CONSOLE_EVENTS = frozenset({"CTRL_C_EVENT", "CTRL_BREAK_EVENT"})


@dataclass(frozen=True)
class Finding:
    path: str
    line: int
    column: int
    message: str
    source: str


def _os_names(tree: ast.AST) -> tuple[set[str], set[str]]:
    """Local names bound to the `os` module and to `os.kill`."""
    modules = {"os"}
    kills: set[str] = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name == "os":
                    modules.add(alias.asname or alias.name)
        elif isinstance(node, ast.ImportFrom) and node.module == "os":
            for alias in node.names:
                if alias.name == "kill":
                    kills.add(alias.asname or alias.name)
    return modules, kills


def _is_os_kill(func: ast.expr, modules: set[str], kills: set[str]) -> bool:
    if isinstance(func, ast.Name):
        return func.id in kills
    return (isinstance(func, ast.Attribute) and func.attr == "kill"
            and isinstance(func.value, ast.Name) and func.value.id in modules)


def _is_console_broadcast(func: ast.expr) -> bool:
    if isinstance(func, ast.Name):
        return func.id == "GenerateConsoleCtrlEvent"
    return isinstance(func, ast.Attribute) and func.attr == "GenerateConsoleCtrlEvent"


def _literal_signal(call: ast.Call) -> ast.expr | None:
    if len(call.args) >= 2:
        return call.args[1]
    for keyword in call.keywords:
        if keyword.arg in ("sig", "signal"):
            return keyword.value
    return None


def _mentions_console_event(node: ast.expr) -> bool:
    return any((isinstance(child, ast.Name) and child.id in CONSOLE_EVENTS)
               or (isinstance(child, ast.Attribute) and child.attr in CONSOLE_EVENTS)
               for child in ast.walk(node))


def scan_text(text: str, path: str) -> tuple[list[Finding], list[str]]:
    """Findings in one source, plus the reasons of the waivers that suppressed one."""
    with warnings.catch_warnings():
        # A syntax warning is the syntax row's verdict, not this one's.
        warnings.simplefilter("ignore", SyntaxWarning)
        try:
            tree = ast.parse(text, filename=path)
        except SyntaxError:
            # ya_python_syntax_lint owns syntax verdicts; a second one here would only differ.
            return [], []
    lines = text.splitlines()
    modules, kills = _os_names(tree)
    findings: list[Finding] = []
    waivers: list[str] = []
    for node in ast.walk(tree):
        if not isinstance(node, ast.Call):
            continue
        message = ""
        if _is_os_kill(node.func, modules, kills):
            signal = _literal_signal(node)
            if (isinstance(signal, ast.Constant) and isinstance(signal.value, int)
                    and signal.value in (0, 1)):
                message = (f"os.kill(pid, {signal.value}) is a console broadcast on Windows,"
                           " not a liveness probe or a termination")
        elif _is_console_broadcast(node.func):
            message = "GenerateConsoleCtrlEvent broadcasts Ctrl+C/Ctrl+Break to a console group"
        elif any(_mentions_console_event(argument)
                 for argument in (*node.args, *(keyword.value for keyword in node.keywords))):
            message = "CTRL_C_EVENT / CTRL_BREAK_EVENT is a console broadcast, not a termination"
        if not message:
            continue
        line = node.lineno
        source = lines[line - 1].strip() if 0 < line <= len(lines) else ""
        if WAIVER in source:
            reason = source.split(WAIVER, 1)[1].strip()
            if reason:
                waivers.append(f"{path}:{line}  {reason}")
                continue
            message += " (the waiver needs a reason after the colon)"
        findings.append(Finding(path, line, node.col_offset + 1, message, source))
    return findings, waivers


def report(findings: list[Finding], waivers: list[str]) -> int:
    for waiver in waivers:
        print(f"[windows-console] waiver  {waiver}")
    if not findings:
        print("[windows-console] no Windows console broadcasts in tracked Python")
        return 0
    print("[windows-console] these calls broadcast Ctrl+C/Ctrl+Break instead of "
          "probing or terminating:", file=sys.stderr)
    for finding in findings:
        print(f"  {finding.path}:{finding.line}:{finding.column}  {finding.message}", file=sys.stderr)
        if finding.source:
            print(f"      {finding.source}", file=sys.stderr)
    print(
        "\n  Liveness is ya_tools.processes.pid_alive. Signals >= 2 terminate on Windows and\n"
        "  are allowed. If the broadcast is the point, say why on the same line:\n"
        f"      {WAIVER} <reason>",
        file=sys.stderr,
    )
    return 1


SELF_TEST_CASES: tuple[tuple[str, str, int, int], ...] = (
    # name, source, expected findings, expected waivers
    ("bad-zero", "import os\nos.kill(child.pid, 0)\n", 1, 0),
    ("bad-one", "import os\nos.kill(child.pid, 1)\n", 1, 0),
    ("bad-aliased-module", "import os as system\nsystem.kill(pid, 0)\n", 1, 0),
    ("bad-imported-name", "from os import kill\nkill(pid, 1)\n", 1, 0),
    ("bad-generate-event", "import ctypes\nctypes.windll.kernel32.GenerateConsoleCtrlEvent(0, pid)\n", 1, 0),
    ("bad-ctrl-argument", "import signal\nproc.send_signal(signal.CTRL_BREAK_EVENT)\n", 1, 0),
    ("good-terminate", "import os\nos.kill(pid, 15)\n", 0, 0),
    ("good-docstring", '"""Never write os.kill(pid, 0) here."""\n', 0, 0),
    ("good-waived", "import os\nos.kill(child.pid, 0)  " + WAIVER + " isolated lab console\n", 0, 1),
    ("bad-empty-waiver", "import os\nos.kill(child.pid, 0)  " + WAIVER + "\n", 1, 0),
)


def self_test() -> int:
    problems: list[str] = []
    for name, source, expected_findings, expected_waivers in SELF_TEST_CASES:
        findings, waivers = scan_text(source, name)
        if len(findings) != expected_findings or len(waivers) != expected_waivers:
            problems.append(f"{name}: expected {expected_findings} finding(s) / "
                            f"{expected_waivers} waiver(s), got {len(findings)} / {len(waivers)}")
    if problems:
        for problem in problems:
            print(f"[windows-console] self-test: {problem}", file=sys.stderr)
        return 1
    print(f"[windows-console] self-test: {len(SELF_TEST_CASES)} cases passed")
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
        print(f"[windows-console] no such root: {args.root}", file=sys.stderr)
        return 1

    result = launch.probe(["git", "-C", str(args.root), "ls-files", "-z"])
    if result.returncode != 0:
        print(f"[windows-console] git ls-files failed: {result.stderr.strip()}", file=sys.stderr)
        return 1
    findings: list[Finding] = []
    waivers: list[str] = []
    for path in (entry for entry in result.stdout.split("\0") if entry):
        if path.startswith(VENDORED) or not path.endswith(".py"):
            continue
        text = (args.root / path).read_text(encoding="utf-8", errors="replace")
        file_findings, file_waivers = scan_text(text, path)
        findings += file_findings
        waivers += file_waivers
    return report(findings, waivers)


if __name__ == "__main__":
    sys.exit(main())
