"""Record a frame sequence from the runtime, deterministically.

A still image cannot show a defect that only appears while the camera moves, and
the eye cannot report one in numbers. This module owns the recording half: a
sequence document names what moves (entity / component / property tracks), the
runtime samples it once per recorded frame, and every frame lands on disk. The
frame index decides everything, so two runs of the same command produce the same
frames byte for byte -- which is what makes a later measurement mean anything.
"""

from __future__ import annotations

import hashlib
from dataclasses import dataclass
from pathlib import Path

from ya_tools.diagnostics.shadow import ConfigRefused, FrameSet, require_expected_cascades


@dataclass
class RecordRecipe:
    """What to record, so the same command can be re-run and compared."""

    project: Path | None
    scene: Path
    sequence: Path | None
    out: Path
    start: int = 90
    count: int = 32
    every: int = 1
    width: int | None = None
    height: int | None = None
    settle: int = 40
    #: Pin the shadow configuration for this recording. A recording that leaves
    #: the cascade count to whatever the machine happens to have saved cannot be
    #: compared with another recording, because the two may have consumed
    #: different configurations.
    config: Path | None = None

    def exit_after(self) -> int:
        # One capture may take two ticks, so allow twice the frame count plus settle.
        return self.start + self.count * 2 + self.settle


def engine_args(recipe: RecordRecipe) -> list[str]:
    """The full runtime command line, in one place so a printed recipe is the recipe."""
    arguments: list[str] = ["--scene", str(recipe.scene)]
    if recipe.config is not None:
        arguments += ["--automation-config", str(recipe.config)]
    if recipe.width is not None:
        arguments += ["--width", str(recipe.width)]
    if recipe.height is not None:
        arguments += ["--height", str(recipe.height)]
    arguments += [
        "--record-dir", str(recipe.out),
        "--record-start", str(recipe.start),
        "--record-count", str(recipe.count),
        "--record-every", str(recipe.every),
        "--exit-after-frame", str(recipe.exit_after()),
        "--no-focus",
        "--log-level", "error",
    ]
    if recipe.sequence is not None:
        arguments += ["--sequence", str(recipe.sequence)]
    return arguments


def record(recipe: RecordRecipe, run) -> FrameSet:
    """Record the sequence and refuse a partial one."""
    recipe.out.mkdir(parents=True, exist_ok=True)
    for name in ("frames.jsonl", "frames.json", "render.json"):
        stale_sidecar = recipe.out / name
        if stale_sidecar.exists():
            stale_sidecar.unlink()
    for stale in recipe.out.glob("frame_*.png"):
        stale.unlink()
    result = run(engine_args(recipe))
    if result is not None and getattr(result, "returncode", 0) not in (0, None):
        raise SystemExit(f"sequence: the runtime exited {result.returncode}")
    frames = FrameSet.load(recipe.out)
    if frames.count() != recipe.count:
        raise SystemExit(f"sequence: asked for {recipe.count} frames, the run wrote {frames.count()}")
    return frames


def frames_identical(left: FrameSet, right: FrameSet) -> tuple[bool, list[int]]:
    """Whether two recordings are the same sequence, and where they differ."""
    differing: list[int] = []
    for index, (a, b) in enumerate(zip(left.paths, right.paths)):
        if hashlib.sha256(a.read_bytes()).digest() != hashlib.sha256(b.read_bytes()).digest():
            differing.append(index)
    return (not differing, differing)


def main(argv: list[str], run=None, project: Path | None = None) -> int:
    import argparse

    parser = argparse.ArgumentParser(prog="sequence", description="Record an authored sequence, frame by frame.")
    sub = parser.add_subparsers(dest="verb", required=True)

    def add_flags(target: argparse.ArgumentParser) -> None:
        target.add_argument("--scene", required=True, type=Path, help="Scene file to load")
        target.add_argument("--sequence", type=Path, default=None, help="Sequence document to sample")
        target.add_argument("--out", required=True, type=Path, help="Directory to record into")
        target.add_argument("--start", type=int, default=90, help="First frame index to record")
        target.add_argument("--count", type=int, default=32, help="How many frames to record")
        target.add_argument("--every", type=int, default=1, help="Frame stride while recording")
        target.add_argument("--config", type=Path, default=None,
                            help="Automation config that pins the render configuration for this recording")
        target.add_argument("--width", type=int, help="Window width")
        target.add_argument("--height", type=int, help="Window height")
        target.add_argument(
            "--expected-cascades",
            type=int,
            default=None,
            help="Refuse unless render.json cascades equals this. Mismatch is not a flicker verdict.",
        )

    record_parser = sub.add_parser("record", help="Record one frame sequence.")
    add_flags(record_parser)
    check_parser = sub.add_parser("check", help="Record twice and prove the sequence repeats.")
    add_flags(check_parser)

    args = parser.parse_args(argv)
    if run is None:
        raise SystemExit("sequence: recording needs a runtime runner")

    def build(out: Path) -> RecordRecipe:
        return RecordRecipe(
            project=project,
            scene=args.scene.expanduser().resolve(),
            sequence=args.sequence.expanduser().resolve() if args.sequence else None,
            out=out.expanduser(),
            start=args.start,
            count=args.count,
            every=args.every,
            width=args.width,
            height=args.height,
            config=args.config.expanduser().resolve() if args.config else None,
        )

    def prove_cascades(directory: Path) -> int | None:
        try:
            sidecar = require_expected_cascades(directory, args.expected_cascades)
        except ConfigRefused as refused:
            print(f"sequence: {refused}")
            return refused.exit_code
        if sidecar is not None:
            print(
                "sequence: consumed "
                f"cascades={sidecar.get('cascades')} "
                f"resolution={sidecar.get('resolution')} "
                f"pipeline={sidecar.get('pipeline')} "
                f"framesInFlight={sidecar.get('framesInFlight')} "
                f"waitGpuPerFrame={sidecar.get('waitGpuPerFrame')}"
            )
        elif args.expected_cascades is not None:
            print(f"sequence: {directory}: missing render.json")
            return 2
        return None

    if args.verb == "record":
        recipe = build(args.out)
        print("sequence: " + " ".join(engine_args(recipe)))
        frames = record(recipe, run)
        print(f"sequence: {frames.count()} frames written to {recipe.out}")
        refused = prove_cascades(recipe.out)
        return 0 if refused is None else refused

    if args.verb == "check":
        base = args.out.expanduser()
        left = record(build(base / "run-a"), run)
        right = record(build(base / "run-b"), run)
        for directory in (base / "run-a", base / "run-b"):
            refused = prove_cascades(directory)
            if refused is not None:
                return refused
        same, differing = frames_identical(left, right)
        if same:
            print(f"sequence: {left.count()} frames reproduce exactly across two runs")
            return 0
        print(f"sequence: {len(differing)} of {left.count()} frames differ between runs: {differing[:8]}")
        return 1

    parser.error(f"unknown verb {args.verb}")
    return 2