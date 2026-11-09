#!/usr/bin/env python3
"""Reject a bare subprocess launch: every command this checkout runs is recorded by one launcher.

`./ya cfg` used to run three setup scripts and four xmake invocations without printing a
line, so a quiet success and a no-op looked identical -- the CLI was a black box nobody
could audit. The fix is not a print at each call site (that is what the CLI already had, and
it drifted the moment a new call site appeared): it is one launcher, `ya_tools.launch`, that
records every child it starts, plus this gate so call sites cannot quietly go back to bare
subprocess.

What counts as a launch: `subprocess.run/Popen/call/check_call/check_output` and
`os.system/os.popen`. `ya_tools/launch.py` is the only file allowed to call them. Inside it,
`run/spawn/probe/capture` record the command; `sample` exists for a repeated MEASUREMENT
(free memory, load average) whose number the caller reports itself, because announcing a
poll every ten seconds buries the record it belongs to.

Scope: the code `./ya` executes -- the CLI package, the setup scripts, the side tools, the
agent wrappers, the CI checks, and `Design/`. Out of scope, on purpose:

  * `Script/automation/` harnesses other than `wasm/` and the top-level `check_*.py`: they
    are separate entry points (a scripted replay, a parity run) that print their own step
    log, and `./ya` never reaches them;
  * vendored third-party trees.

A one-off exception must say why, on the line or the two above it:

      completed = subprocess.run(...)  # launch-ok: <reason a reader can judge>

Exit 0 when the surface routes every launch through the launcher, 1 otherwise.
"""

from __future__ import annotations

import ast
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
LAUNCHER = "Script/ya_tools/launch.py"
MARKER = "launch-ok:"

SUBPROCESS_CALLS = {"run", "Popen", "call", "check_call", "check_output"}
OS_CALLS = {"system", "popen"}


def in_scope(relative: str) -> bool:
    """Whether `./ya` can execute this file (see the docstring for what is out)."""
    if relative == LAUNCHER:
        return False
    # A test asserts ON the child it starts, and its output is the test's own report: the
    # launcher line would be noise in the middle of it. Excluded by name, not by directory,
    # so a test written outside the usual place is still recognised.
    if relative.rsplit("/", 1)[-1].startswith("test_"):
        return False
    # Everything under Script/ is code ./ya can execute; Design/ is generated content the CLI
    # writes; Engine/Test/Integration/ holds the engine-level harnesses that used to be flat
    # Script/*.py and Script/automation/{wasm,check_*}, so the same rule covers them. Project
    # automation (Example/*/Tests/Automation) stays out, exactly as the equivalent
    # Script/automation/<project>/ tree was out.
    if relative.startswith(("Engine/Test/Integration/render/", "Engine/Test/Integration/sprite2d/",
                            "Engine/Test/Integration/editor/")):
        # These were Script/automation/<project>/ trees, out of the recorded-launch rule on main
        # too. Moving them did not make them ./ya entry points.
        return False
    return relative.startswith(("Script/", "Design/", "Engine/Test/Integration/"))


def candidates() -> list[Path]:
    paths = [path for path in sorted(ROOT.glob("Script/**/*.py"))
             if in_scope(path.relative_to(ROOT).as_posix())]
    paths += [path for path in sorted(ROOT.glob("Design/*.py"))
              if in_scope(path.relative_to(ROOT).as_posix())]
    paths += [path for path in sorted(ROOT.glob("Engine/Test/Integration/**/*.py"))
              if in_scope(path.relative_to(ROOT).as_posix())]
    return paths


def bare_launches(path: Path) -> list[tuple[int, str]]:
    """Every unrecorded child launch in one file, as (line, call)."""
    source = path.read_text(encoding="utf-8", errors="replace")
    text = source.splitlines()
    found: list[tuple[int, str]] = []
    for node in ast.walk(ast.parse(source, filename=str(path))):
        if not isinstance(node, ast.Call) or not isinstance(node.func, ast.Attribute):
            continue
        owner = node.func.value
        if not isinstance(owner, ast.Name):
            continue
        name = node.func.attr
        if owner.id == "subprocess" and name in SUBPROCESS_CALLS:
            call = "subprocess." + name
        elif owner.id == "os" and name in OS_CALLS:
            call = "os." + name
        else:
            continue
        window = text[max(0, node.lineno - 3): node.lineno]
        if any(MARKER in line for line in window):
            continue
        found.append((node.lineno, call))
    return found


def main() -> int:
    scanned = candidates()
    offenders: list[tuple[Path, int, str]] = []
    for path in scanned:
        try:
            offenders.extend((path, line, call) for line, call in bare_launches(path))
        except SyntaxError as error:
            print(f"[launch] cannot parse {path}: {error}", file=sys.stderr)
            return 1
    if not offenders:
        print(f"[launch] {len(scanned)} tool(s) route every child through ya_tools.launch")
        return 0
    print("[launch] these launch a child process without recording it:", file=sys.stderr)
    for path, line, call in offenders:
        print(f"  {path.relative_to(ROOT).as_posix()}:{line}: {call}", file=sys.stderr)
    for note in (
        "",
        "  Route it through ya_tools.launch (run/spawn/probe/capture): that is where the",
        "  [ya] <argv> record comes from, and it is what makes ./ya auditable.",
        "  Use launch.sample for a repeated measurement the caller reports itself, or add",
        "  # launch-ok: <reason> when a bare call is genuinely the right thing.",
    ):
        print(note, file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
