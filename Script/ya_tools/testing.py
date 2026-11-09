"""Script suites: what "run the script regressions" means, in one place.

This is not a task DSL. There are exactly two kinds of script suite, and each one is an
existing entry point with its prerequisites written down:

  scripts                      the build-free check table (Script/ya_tools/checks/__init__.py) --
                               the same rows ./ya lint runs, so lint and this command
                               cannot cover different trees.
  scripts/<check name>         ONE row of that table (scripts/rpg-validation,
                               scripts/python-syntax, ...). Naming a row is how you run
                               the expensive or narrowly relevant check alone.
  rpg                          the RPG prototype's WINDOWED end-to-end groups, under the
                               global desktop lock: they open a real window and need a GPU,
                               and they are not part of any build matrix.

What a suite must tell a reader, per the review: its purpose, what it needs, whether it
builds anything, whether it occupies the desktop, and what success means. That is the
Suite record below -- printed by --list-suites instead of living in someone's notes.
"""

from __future__ import annotations

import dataclasses
import subprocess
import sys

from ya_tools import checks, environment
from ya_tools import launch  # the one place this tooling records a child process

SCRIPT_DIR = environment.SCRIPT_DIR
REPO_ROOT = environment.REPO_ROOT

SCRIPTS = "scripts"
RPG = "rpg"


@dataclasses.dataclass(frozen=True)
class Suite:
    """One named suite: purpose, prerequisites, and the command that runs it."""

    name: str
    purpose: str
    needs: tuple[str, ...]
    builds: bool
    desktop: bool
    success: str


SUITES: tuple[Suite, ...] = (
    Suite(SCRIPTS,
          "every build-free script check: source-shape gates, the Python tree, and the static RPG validation",
          needs=("declared Python interpreter", "git", "a configured checkout for the build-graph rows"),
          builds=False,
          desktop=False,
          success="each row passes, or reports ENVIRONMENT/stale with the command that fixes it"),
    Suite(SCRIPTS + "/<check>",
          "one row of that table, by name (scripts/rpg-validation is a gate; so is scripts/web-package-test)",
          needs=("names itself; a row needing the locked Python environment says so",),
          builds=False,
          desktop=False,
          success="that row's own verdict"),
    Suite(RPG,
          "the RPG prototype's windowed end-to-end groups (input, time, battle, world)",
          needs=("built project binaries", "a GPU", "a desktop session"),
          builds=True,
          desktop=True,
          success="every selected case passes; system notifications announce when the pointer is taken"),
)


def _suite(name: str) -> Suite | None:
    for suite in SUITES:
        if suite.name == name:
            return suite
    return None


def describe() -> int:
    """--list-suites: what can I run here, and what does it cost me."""
    for suite in SUITES:
        flags = []
        flags.append("builds" if suite.builds else "no build")
        flags.append("takes the desktop" if suite.desktop else "no desktop")
        print(f"{suite.name:<28} {', '.join(flags)}")
        print(f"{'':<28} {suite.purpose}")
        print(f"{'':<28} needs: {'; '.join(suite.needs)}")
        print(f"{'':<28} success: {suite.success}")
    print("")
    print("checks inside the scripts suite (./ya lint --list shows the same table):")
    for row in checks.CHECKS:
        print(f"  {SCRIPTS}/{row.name}")
    return 0


def _run_rpg() -> int:
    """The windowed groups, serialized against every other desktop-touching run."""
    interpreter = str(environment.project_env_python())
    if not environment.project_env_python().is_file():
        print("[suite] the locked Python environment is missing: ./ya setup", file=sys.stderr)
        return 2
    command = [interpreter, str(SCRIPT_DIR / "agent" / "ya_lock.py"), "--kind", "desktop", "run", "--",
               interpreter, str(REPO_ROOT / "Example/2DRpgPrototype/Tests/Automation/ci_rpg_tests.py"), "input", "time", "battle", "world"]
    return launch.run(command, cwd=REPO_ROOT).returncode


def run(name: str) -> int:
    if name == SCRIPTS:
        return checks.run()
    if name.startswith(SCRIPTS + "/"):
        row = name[len(SCRIPTS) + 1:]
        return checks.run([row])
    if name == RPG:
        return _run_rpg()
    print(f"[suite] unknown suite {name!r}", file=sys.stderr)
    print("[suite] ./ya test --list-suites prints what exists", file=sys.stderr)
    return 2
