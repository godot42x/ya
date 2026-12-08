#!/usr/bin/env python3
"""No host-specific absolute path in a tracked file.

A path like `/Users/<name>/...` or `C:/Users/<name>/...` records the machine that wrote the line:
it names its owner, cannot be run anywhere else, and is the same leak in a commit message. The
unpushed history carried it in twelve `Verified:` lines and a handful of review notes; the rule
and its commit-gate half exist so the next line does not.

Commands name the workspace root instead -- `${workspace_root}` (the checkout root) or `${home}`
-- and say the platform in prose ("darwin/arm64", "linux/x86_64"). Repository-relative paths
need neither.

Historical evidence keeps its own bytes: recorded run logs and bench artifacts are allowlisted by
path prefix with a reason, because rewriting them would falsify what was actually printed.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_absolute_paths [--self-test]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
ALLOWLIST = REPO / "Script" / "ya_tools" / "checks" / "absolute_paths_allow.tsv"

#: POSIX home paths and Windows user paths. `/usr`, `/etc`, `C:/Windows` are not host-specific.
HOST_PATH = re.compile(r"(?<![\w/])(?:/(?:Users|home)/[A-Za-z0-9._-]+|[A-Za-z]:[/\\]Users[/\\][A-Za-z0-9._-]+)")


def load_allowlist() -> list[tuple[str, str]]:
    entries: list[tuple[str, str]] = []
    if not ALLOWLIST.is_file():
        return entries
    for line in ALLOWLIST.read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        if len(parts) < 2 or line.startswith("#") or not parts[0].strip():
            continue
        entries.append((parts[0].strip(), parts[1].strip()))
    return entries


def scan_text(text: str, label: str) -> list[str]:
    findings: list[str] = []
    for number, line in enumerate(text.splitlines(), start=1):
        match = HOST_PATH.search(line)
        if match is None:
            continue
        findings.append(f"{label}:{number}: host-specific path {match.group(0)!r}")
    return findings


def tracked_files() -> list[str]:
    out = launch.probe(["git", "ls-files", "-z"], cwd=REPO, capture_output=True)
    if out.returncode != 0:
        raise SystemExit(f"check_absolute_paths: git ls-files failed: {out.stderr.strip()}")
    return [name for name in out.stdout.split("\0") if name]


def scan_repository() -> tuple[list[str], list[str]]:
    """Return (blocking findings, allowlisted findings)."""
    allowed = load_allowlist()
    findings: list[str] = []
    suppressed: list[str] = []
    for name in tracked_files():
        reason = next((why for prefix, why in allowed if name.startswith(prefix)), None)
        try:
            text = (REPO / name).read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        hits = scan_text(text, name)
        if reason is not None:
            suppressed.extend(f"{hit} (allowed: {reason})" for hit in hits)
        else:
            findings.extend(hits)
    return findings, suppressed


def self_test() -> int:
    cases = [
        ("a posix home path is refused", "cd /Users/norm/ya && ./ya b", 1),
        ("a windows user path is refused", "lib C:/Users/norm/ya/build/x.lib", 1),
        ("the workspace placeholder passes", "cd ${workspace_root} && ./ya b", 0),
        ("a repository-relative path passes", "./build/macosx/arm64/release/ya-runtime", 0),
        ("a system path is not a host path", "atos -o /usr/lib/libc++abi.dylib", 0),
    ]
    failures = 0
    for label, text, expected in cases:
        found = len(scan_text(text, "<case>"))
        if found != expected:
            failures += 1
            print(f"FAIL self-test {label}: expected {expected}, got {found}")
        else:
            print(f"ok   self-test {label}")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    findings, suppressed = scan_repository()
    for finding in findings:
        print(finding)
    if findings:
        print(f"{len(findings)} host-specific absolute path(s); use ${{workspace_root}}/relative paths and say the platform")
        return 1
    print(f"no host-specific absolute paths in tracked files ({len(suppressed)} allowed as recorded evidence)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
