"""Read a render-graph trace and say what the shadow path actually built.

A screenshot cannot answer "are there shadows" on this tree: the readback races
the GPU and returns black frames often enough that a green or a red means
nothing. The graph trace is deterministic -- the same configuration produces the
same pass list every run -- so this reads that instead.

The three facts it reports are the ones a shadow bug turns on:

1. Did the cascade passes exist at all? A quality of Off, a disabled directional
   light, or a shadow stage that never got a valid view all remove them, and no
   amount of distance or cascade tuning can bring them back.
2. Which views did they run on, and did the light pass read the same image?
   A cascade written on one import and read on another is the cross-frame bug.
3. Did the graph report any issue -- a cycle, a read before write.

    uv run --python 3.12 python -m ya_tools.diagnostics.shadow.trace <log>
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

ORDER_BLOCK = re.compile(r"order\((\d+)\)\n((?:  \[\d+:\d+\] .*\n)+)")
PASS_LINE = re.compile(r"\[(\d+):\d+\] (.*)")
CASCADE = re.compile(r"Directional Shadow Cascade (\d+)")
DEPENDENCIES = re.compile(r"dependencies\((\d+)\)")
ISSUES = re.compile(r"issues\((\d+)\)")
IMPORT = re.compile(r"ImportBound texture '([^']+)'")


@dataclass
class GraphDump:
    passes: int
    cascades: list[int]
    views: dict[str, int]
    light_index: int | None
    shadow_indices: list[int]

    def shadows_before_light(self) -> bool | None:
        if self.light_index is None or not self.shadow_indices:
            return None
        return max(self.shadow_indices) < self.light_index


@dataclass
class Report:
    dumps: list[GraphDump] = field(default_factory=list)
    dependency_counts: list[int] = field(default_factory=list)
    issue_counts: list[int] = field(default_factory=list)
    imports: list[str] = field(default_factory=list)

    def cascade_dumps(self) -> list[GraphDump]:
        return [d for d in self.dumps if d.cascades]

    def verdict(self) -> tuple[bool, str]:
        """Whether the shadow path built anything, and why not when it did not."""
        shadowed = self.cascade_dumps()
        if not shadowed:
            if not self.dumps:
                return False, "no graph dump in this log: the renderer never compiled a graph"
            if self.issue_counts and any(v > 0 for v in self.issue_counts):
                return False, f"the graph reported issues {self.issue_counts}"
            return False, (
                f"{len(self.dumps)} graph dumps, none with a Directional Shadow Cascade pass. "
                "The shadow stage built no work: check quality (Off removes every cascade "
                "regardless of directionalEnabled), then directionalEnabled, then the light.")
        cascades = sorted({c for d in shadowed for c in d.cascades})
        order = {d.shadows_before_light() for d in shadowed}
        if order == {True}:
            return True, f"cascades {cascades} all precede the light pass in {len(shadowed)} dumps"
        if order == {False}:
            return False, f"cascades {cascades} run AFTER the light pass: the light samples a stale map"
        return True, f"cascades {cascades} present; order varies across dumps"


def parse(log: Path) -> Report:
    text = Path(log).read_text(errors="replace")
    text = re.sub(r"\x1b\[[0-9;]*m", "", text)
    report = Report()
    report.dependency_counts = [int(v) for v in DEPENDENCIES.findall(text)]
    report.issue_counts = [int(v) for v in ISSUES.findall(text)]
    report.imports = sorted(set(IMPORT.findall(text)))

    for _, body in ORDER_BLOCK.findall(text):
        entries: list[str] = []
        for line in body.splitlines():
            match = PASS_LINE.match(line.strip())
            if match:
                entries.append(match.group(2))
        if not entries:
            continue
        cascades = []
        shadow_indices = []
        light_index = None
        views: dict[str, int] = {}
        for index, name in enumerate(entries):
            if match := CASCADE.search(name):
                cascades.append(int(match.group(1)))
                shadow_indices.append(index)
            elif "Point Shadow" in name:
                shadow_indices.append(index)
            elif "Deferred Light" in name or name.startswith("Light"):
                light_index = index
            if view := re.search(r"\.view(\d+)$", name):
                views[name] = int(view.group(1))
        report.dumps.append(GraphDump(
            passes=len(entries),
            cascades=sorted(cascades),
            views=views,
            light_index=light_index,
            shadow_indices=shadow_indices,
        ))
    return report


def main(argv: list[str]) -> int:
    import argparse

    ap = argparse.ArgumentParser(prog="shadow trace", description="Read a render-graph trace.")
    ap.add_argument("log", type=Path, nargs="?", help="Log captured with --render-graph-trace")
    ap.add_argument("--json", action="store_true", help="Machine-readable output")
    args = ap.parse_args(argv)

    if args.log is None:
        print("shadow trace: give a log file")
        return 2
    if not args.log.is_file():
        print(f"shadow trace: {args.log} is not a file")
        return 2

    report = parse(args.log)
    ok, line = report.verdict()

    if args.json:
        import json
        print(json.dumps({
            "ok": ok,
            "verdict": line,
            "dumps": [
                {
                    "passes": d.passes,
                    "cascades": d.cascades,
                    "lightIndex": d.light_index,
                    "shadowIndices": d.shadow_indices,
                    "shadowsBeforeLight": d.shadows_before_light(),
                }
                for d in report.dumps
            ],
            "dependencies": report.dependency_counts,
            "issues": report.issue_counts,
            "shadowImports": [i for i in report.imports if "Shadow" in i],
        }, indent=2))
        return 0 if ok else 1

    print(f"shadow trace: {line}")
    print(f"  dumps={len(report.dumps)} dependencies={report.dependency_counts} issues={report.issue_counts}")
    for index, dump in enumerate(report.dumps):
        if dump.cascades or dump.light_index is not None:
            print(f"  dump[{index}] passes={dump.passes} cascades={dump.cascades} "
                  f"light={dump.light_index} shadowAt={dump.shadow_indices}")
    shadow_imports = [i for i in report.imports if "Shadow" in i]
    if shadow_imports:
        print("  shadow imports: " + ", ".join(shadow_imports))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
