#!/usr/bin/env python3
"""A run that logged errors or per-frame spam is a red, judged from its own census.

Why
---
The logging rules are not new -- no per-frame logging, no warning left unread --
but nothing failed when they were broken. The engine records every line into an
in-process census and writes it beside the log when the run ends, so the evidence
already exists. This reads it.

What is judged
--------------
From the newest census sidecar under Engine/Saved/Logs:

  errors   any signature at Error or above.
  spam     a signature whose count is at least half the run frames. A line that
           fires once per tick costs a lock and a normalisation every frame and
           buries the warnings this engine wants visible.

No sidecar means no run has happened since this was added; that is skipped, not
passed, and says so.

Usage
----
    uv run --python 3.12 python -m ya_tools.checks.check_run_log
"""

from __future__ import annotations

import json
import sys

from ya_tools.logscan import SPAM_ALLOWED
from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
LOG_DIR = REPO / "Engine/Saved/Logs"
MIN_FRAMES = 120
SPAM_RATIO = 0.5
ERROR_LEVEL = 500


def newest_census():
    if not LOG_DIR.is_dir():
        return None
    sidecars = sorted(LOG_DIR.glob("*.census.json"), key=lambda p: p.stat().st_mtime)
    return sidecars[-1] if sidecars else None


def collect(data):
    frames = int(data.get("frame") or 0)
    entries = data.get("entries") or []
    problems = []
    for entry in entries:
        level = int(entry.get("level") or 0)
        count = int(entry.get("count") or 0)
        source = entry.get("source") or "?"
        sample = (entry.get("sample") or "").strip()[:140]
        if level >= ERROR_LEVEL:
            problems.append("error  " + str(count) + "x  " + source + ": " + sample)
            continue
        if frames >= MIN_FRAMES and count / frames >= SPAM_RATIO and source not in SPAM_ALLOWED:
            problems.append("spam   " + str(count) + "/" + str(frames) + " frames  " + source + ": " + sample)
    return frames, entries, problems


def main() -> int:
    path = newest_census()
    if path is None:
        print("run-log: no census sidecar yet; nothing to judge")
        return 0
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print("run-log: " + path.name + " is unreadable: " + str(exc))
        return 1

    frames, entries, problems = collect(data)
    print("run-log: " + path.name + " frame=" + str(frames) + " entries=" + str(len(entries)))
    for problem in problems:
        print("  " + problem)
    print("run-log: " + str(len(problems)) + " problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
