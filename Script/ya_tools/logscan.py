"""What one run said, reduced to what a reader has to act on.

A run writes hundreds of lines of Trace, Debug and Info around a handful that
matter. Reading the tail is not reading the run: a warning that fired once at
startup scrolls away, and the same warning can fire ten thousand times and bury
everything else. This reduces a log to signatures -- one row per distinct
message, with a count -- so a reader sees the whole run at a glance.

Three levels of judgement, weakest first:

    fatal    Error, Assert, and crash/validation markers. Always shown.
    warn     Warn. Shown, deduplicated.
    noise    Known-benign signatures. Counted, hidden unless asked for.

Deduplication is by signature, not by line: digits and pointers differ between
occurrences of the same message, so both are folded to a placeholder before
comparison. The first literal of each signature is kept for the report.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
LOG_DIR = REPO / "Engine/Saved/Logs"

# [Warn]	Core VulkanRender.cpp:414   message
LINE = re.compile(
    r"\[(Trace|Debug|Info|Warn|Error|Assert)\]\s*(?:\w+\s+)?([A-Za-z0-9_]+\.(?:cpp|cc|h|hpp|inl|slang|lua|py)):(\d+)\s*(.*)"
)

# Signatures fold the parts that change between occurrences of one message.
_DIGITS = re.compile(r"-?\b\d+(?:\.\d+)?\b")
_POINTERS = re.compile(r"0x[0-9a-fA-F]+")
_ADDRESS = re.compile(r"\b\d{6,}\b")

# Signatures that are known to be environmental, not defects. Each entry says why,
# because a noise list with no reasons is how real warnings get hidden.
# Signatures known to be environmental or by design, with the reason each is allowed.
# One list, read by both the log report and the lint check: two copies of a whitelist
# is how an entry gets added to one and silently keeps failing in the other.
NOISE = {
    "VK_EXT_DEBUG_UTILS_EXTENSION_NAME is not supported": "driver feature; labels degrade, rendering does not",
    "vkCmdBeginDebugUtilsLabelEXTnot available": "same driver gap as above",
    "vkCmdEndDebugUtilsLabelEXTnot available": "same driver gap as above",
    "vkQueueBeginDebugUtilsLabelEXTnot available": "same driver gap as above",
    "vkQueueEndDebugUtilsLabelEXTnot available": "same driver gap as above",
    "Swap chain is out of date or suboptimal": "expected on window resize",
}

# Per-frame logging that is accepted, with the reason. A profiler scope is meant to
# fire per call and is gated by the profiling build flag; anything else repeating near
# every frame is the defect this gate exists for.
SPAM_ALLOWED = {
    "Instrumentor.h": "profile scope; emits only under YA_PROFILE_ENABLE",
}

FATAL_MARKERS = ("Validation Error", "VUID", "device lost", "VK_ERROR_DEVICE_LOST",
                 "assert", "Assertion", "CRASH_HIT", "0xC0000")


@dataclass
class Signature:
    level: str
    source: str
    message: str
    count: int = 0
    first_line: int = 0
    sample: str = ""
    detail: list[str] = field(default_factory=list)


@dataclass
class Report:
    path: str
    total_lines: int = 0
    levels: Counter = field(default_factory=Counter)
    fatal: list[Signature] = field(default_factory=list)
    warn: list[Signature] = field(default_factory=list)
    noise: list[Signature] = field(default_factory=list)


def signature_of(message: str) -> str:
    folded = _POINTERS.sub("0xP", message)
    folded = _ADDRESS.sub("N", folded)
    folded = _DIGITS.sub("N", folded)
    return folded.strip()


def classify(sig: str) -> str:
    if any(marker in sig for marker in FATAL_MARKERS):
        return "fatal"
    for known in NOISE:
        if signature_of(known) in sig or known in sig:
            return "noise"
    return "warn"


def scan(path: Path) -> Report:
    report = Report(path=str(path))
    text = path.read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()
    report.total_lines = len(lines)

    seen: dict[tuple[str, str], Signature] = {}
    # A diagnostic may continue across lines that carry no level prefix (compiler
    # output, caret markers, blank separators). Those belong to the line above;
    # dropping them is how a warning arrives with its reason missing.
    continuation: Signature | None = None
    for number, line in enumerate(lines, start=1):
        match = LINE.search(line)
        if not match:
            joined = line.strip()
            if continuation is not None and joined:
                continuation.detail.append(joined)
            continue
        level, source, _line_no, message = match.groups()
        report.levels[level] += 1
        if level in ("Trace", "Debug", "Info"):
            continuation = None
            continue

        sig = signature_of(message)
        key = (level, sig)
        if key not in seen:
            seen[key] = Signature(level=level, source=source, message=sig,
                                  first_line=number, sample=line.strip())
        seen[key].count += 1
        continuation = seen[key]

    for sig in seen.values():
        kind = "fatal" if sig.level in ("Error", "Assert") else classify(sig.message)
        if sig.level == "Error" and any(m in sig.message for m in FATAL_MARKERS):
            kind = "fatal"
        getattr(report, kind).append(sig)

    for group in (report.fatal, report.warn, report.noise):
        group.sort(key=lambda s: (-s.count, s.source))
    return report


def newest_census() -> Path | None:
    """The sidecar a finished process left beside its log, when there is one."""
    if not LOG_DIR.is_dir():
        return None
    sidecars = sorted(LOG_DIR.glob("*.census.json"), key=lambda p: p.stat().st_mtime)
    return sidecars[-1] if sidecars else None


def newest_log() -> Path | None:
    if not LOG_DIR.is_dir():
        return None
    logs = sorted(LOG_DIR.glob("YA-*.log"), key=lambda p: p.stat().st_mtime)
    return logs[-1] if logs else None


def render(report: Report, show_noise: bool) -> str:
    out = [f"{Path(report.path).name}  {report.total_lines} lines"]
    out.append("  " + "  ".join(f"{k}={report.levels[k]}" for k in
                                ("Trace", "Debug", "Info", "Warn", "Error", "Assert")))

    def block(title: str, group: list[Signature]) -> None:
        if not group:
            return
        out.append(f"\n{title} ({len(group)} signature(s)):")
        for sig in group:
            out.append(f"  {sig.count:6d}x  {sig.source}: {sig.message}")
            for extra in sig.detail[:3]:
                out.append(f"           {extra[:150]}")

    block("ERROR / ASSERT", report.fatal)
    block("WARN", report.warn)
    if show_noise:
        block("KNOWN-NOISE", report.noise)
    elif report.noise:
        hidden = sum(s.count for s in report.noise)
        out.append(f"\n  ({hidden} known-noise line(s) hidden; --noise to show)")

    if not report.fatal and not report.warn:
        out.append("\n  clean: nothing to act on this run")
    return "\n".join(out)


def spam_report(census_path: Path, min_frames: int = 120, per_frame: float = 0.5) -> list[dict]:
    """Signatures that repeat near every frame of a finished run.

    A line that fires once per tick is a defect in the logging itself: it costs a
    lock and a normalisation on every frame, it multiplies the log by orders of
    magnitude, and it buries the warnings this tooling exists to surface. Judged
    from the census a finished process left behind, so it needs no re-run.
    """
    try:
        data = json.loads(census_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return []
    frames = int(data.get("frame") or 0)
    if frames < min_frames:
        return []
    out = []
    for entry in data.get("entries") or []:
        count = float(entry.get("count") or 0)
        ratio = count / frames
        if ratio >= per_frame:
            source = entry.get("source") or "?"
            if source in SPAM_ALLOWED:
                continue
            out.append({"source": source,
                        "sample": (entry.get("sample") or "").strip()[:120],
                        "count": int(count), "frames": frames, "per_frame": ratio})
    out.sort(key=lambda item: item["count"], reverse=True)
    return out


def as_json(report: Report, show_noise: bool) -> str:
    return json.dumps({
        "path": report.path,
        "total_lines": report.total_lines,
        "levels": dict(report.levels),
        "fatal": [vars(s) for s in report.fatal],
        "warn": [vars(s) for s in report.warn],
        "noise": [vars(s) for s in report.noise] if show_noise else [],
    }, indent=2)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", nargs="?", help="A log file; defaults to the newest under Engine/Saved/Logs.")
    parser.add_argument("--noise", action="store_true", help="Also show known-benign signatures.")
    parser.add_argument("--json", action="store_true", help="Print one JSON document.")
    parser.add_argument("--fail-on", choices=("fatal", "warn", "spam", "never"), default="never",
                        help="Exit 1 when the run reached this level (default: never).")
    args = parser.parse_args(argv)

    path = Path(args.path) if args.path else newest_log()
    if path is None or not path.is_file():
        print("no log found", file=sys.stderr)
        return 2

    census_path = path.with_suffix(".census.json")
    spam = spam_report(census_path) if census_path.is_file() else []

    report = scan(path)
    print(as_json(report, args.noise) if args.json else render(report, args.noise))

    if spam:
        print(f"\nTICK SPAM ({len(spam)} signature(s) fire near every frame):")
        for item in spam[:8]:
            print(f"  {item['count']:6d}/{item['frames']} frames  {item['source']}: {item['sample']}")
        print("  a per-frame line belongs behind a gate or out of the loop")

    if args.fail_on == "fatal" and report.fatal:
        return 1
    if args.fail_on == "warn" and (report.fatal or report.warn):
        return 1
    if args.fail_on == "spam" and spam:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
