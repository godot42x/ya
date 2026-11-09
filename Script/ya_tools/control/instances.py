"""The engine's published instance records: who is running, and how to reach them.

The engine writes one `<stem>.instance.json` per live run into
`tempfile.gettempdir()/ya-instances` (`Core/Os/InstanceRegistry`). The record carries
its own claim key, so a reader never reproduces the file-name hashing; this module
only reads, filters and reports.

Two facts the record does **not** carry, and that the callers must supply instead:

* liveness -- a SIGKILLed process leaves its record behind, so "is this pid alive"
  is checked here rather than assumed;
* whether the automation server is listening -- `controlPort` is the port the run
  asked for. `controlPort == 0` means "this run serves no automation requests",
  which is the one thing a driver can never work around.
"""

from __future__ import annotations

import os
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path

INSTANCE_DIR_NAME = "ya-instances"
RECORD_SUFFIX = ".instance.json"

MODE_EDITOR = "editor"
MODE_GAME = "game"


def instance_directory() -> Path:
    """Where the engine publishes records (the engine owns this location)."""
    return Path(tempfile.gettempdir()) / INSTANCE_DIR_NAME


def is_process_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except OSError as exc:  # EPERM: it exists, but belongs to someone else.
        return isinstance(exc, PermissionError)
    return True


@dataclass(frozen=True)
class Instance:
    """One published record, parsed."""

    pid: int
    key: str
    mode: str
    project: str
    control_port: int
    started_at_unix_ms: int
    record_path: Path

    @property
    def drivable(self) -> bool:
        """True when this run serves automation requests we can talk to."""
        return self.control_port > 0

    @property
    def uptime_s(self) -> int:
        if not self.started_at_unix_ms:
            return 0
        return max(0, int(time.time()) - self.started_at_unix_ms // 1000)

    def belongs_to(self, root: Path) -> bool:
        """True when the record's project lives inside `root` (its own checkout)."""
        project = self.project
        if not project:
            return False
        try:
            Path(project).resolve().relative_to(Path(root).resolve())
        except (ValueError, OSError):
            return False
        return True

    def as_json(self, checkout: Path | None = None) -> dict:
        return {
            "pid": self.pid,
            "mode": self.mode,
            "project": self.project,
            "controlPort": self.control_port,
            "startedAtUnixMs": self.started_at_unix_ms,
            "thisCheckout": self.belongs_to(checkout) if checkout is not None else False,
        }

    def describe(self, checkout: Path | None = None) -> str:
        reachable = (f"control port {self.control_port}" if self.drivable
                     else "no control port (not drivable)")
        marker = "  <== this checkout" if checkout is not None and self.belongs_to(checkout) else ""
        return (f"pid {self.pid:<7} {self.mode or '?':<6} {self.uptime_s:>5}s  "
                f"{reachable:<34} {self.project or '<no project>'}{marker}")


def _parse_record(path: Path) -> dict[str, str]:
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return {}
    fields: dict[str, str] = {}
    for line in lines:
        name, separator, value = line.partition("=")
        if separator:
            fields[name.strip()] = value.strip()
    return fields


def _to_int(value: str | None, default: int = 0) -> int:
    try:
        return int(value) if value not in (None, "") else default
    except (TypeError, ValueError):
        return default


def read_records(directory: Path | None = None) -> list[Instance]:
    """Every published record; a record without a pid or key is not one."""
    root = Path(directory) if directory is not None else instance_directory()
    records: list[Instance] = []
    for path in sorted(root.glob("*" + RECORD_SUFFIX)):
        fields = _parse_record(path)
        pid = _to_int(fields.get("pid"))
        key = fields.get("key", "")
        if pid <= 0 or not key:
            continue
        records.append(Instance(
            pid=pid,
            key=key,
            mode=fields.get("mode", ""),
            project=fields.get("project", ""),
            control_port=_to_int(fields.get("controlPort")),
            started_at_unix_ms=_to_int(fields.get("startedAtUnixMs")),
            record_path=path,
        ))
    return records


def select(project: Path | str | None = None, mode: str | None = None,
           directory: Path | None = None, alive=None) -> tuple[list[Instance], int]:
    """Live instances matching the filters, plus how many stale records were dropped."""
    live = is_process_alive if alive is None else alive
    wanted_project = str(project) if project is not None else None
    matches: list[Instance] = []
    stale = 0
    for instance in read_records(directory):
        if not live(instance.pid):
            stale += 1
            try:
                os.unlink(instance.record_path)
            except OSError:
                pass
            continue
        if wanted_project is not None and instance.project != wanted_project:
            continue
        if mode is not None and instance.mode != mode:
            continue
        matches.append(instance)
    matches.sort(key=lambda instance: instance.started_at_unix_ms)
    return matches, stale


def describe_many(instances_: list[Instance], checkout: Path | None = None) -> list[str]:
    return ["  " + instance.describe(checkout) for instance in instances_]
