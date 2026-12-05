
"""Turn a recorded frame sequence into a statement about motion stability.

A still frame cannot show a defect that only appears while the camera moves, and
the human eye cannot report one in numbers. This module owns the numbers: it
reads the frames a recording produced and answers three questions about them.

1. Did the frames move at all? A sequence where every frame is identical means
   the motion never reached the renderer, and every later verdict would be empty.
2. How far did the picture change between frames, and where? The share of
   changed pixels, and the region that changed most.
3. Did a tracked screen-space edge move smoothly, or in steps? A shadow map that
   snaps to a texel grid makes edges hold still for several frames and then jump
   by about one texel; a shadow map that does not snap makes them crawl. The two
   look the same in a still frame and completely different in this table.

The tracked edge is measured along one horizontal band: for each frame the
strongest bright-to-dark transition near the previous position is the edge. That
is enough for a shadow boundary crossing a lit floor, which is the case the
recorder was built for.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np
from PIL import Image

RENDER_SIDECAR_NAME = "render.json"


class ConfigRefused(Exception):
    """The recording is not the configuration the caller asked for.

    This is neither a green nor a flicker-red: the measurement is invalid until
    the consumed cascade count matches. Exit code 2.
    """

    exit_code = 2


def load_render_sidecar(directory: Path) -> dict | None:
    path = Path(directory) / RENDER_SIDECAR_NAME
    if not path.is_file():
        return None
    document = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(document, dict):
        raise ConfigRefused(f"{path}: not a JSON object")
    return document


def require_expected_cascades(directory: Path, expected: int | None) -> dict | None:
    """Refuse a conclusion when the recording's consumed cascade count is not
    the one the caller named. expected=None means 'do not gate'.
    """
    sidecar = load_render_sidecar(directory)
    if expected is None:
        return sidecar
    if sidecar is None:
        raise ConfigRefused(
            f"{directory}: missing {RENDER_SIDECAR_NAME}; cannot prove cascades={expected}"
        )
    recorded = sidecar.get("cascades")
    if recorded != expected:
        raise ConfigRefused(
            f"{directory}: recorded cascades={recorded} expected={expected} "
            f"(refused: not a flicker verdict)"
        )
    return sidecar


@dataclass
class FrameSet:
    """The frames of one recording, in index order."""

    paths: list[Path]

    @classmethod
    def load(cls, directory: Path) -> "FrameSet":
        paths = sorted(Path(directory).glob("frame_*.png"))
        if not paths:
            raise SystemExit(f"no frame_*.png in {directory}")
        return cls(paths)

    def luminance(self, index: int) -> np.ndarray:
        image = Image.open(self.paths[index]).convert("L")
        return np.asarray(image, dtype=np.float32)

    def count(self) -> int:
        return len(self.paths)


@dataclass
class DeltaReport:
    moved: bool
    changed_share: list[float]
    peak_share: float
    peak_frame: int


@dataclass
class EdgeTrack:
    rows: tuple[int, int]
    columns: tuple[int, int]
    positions: list[float] = field(default_factory=list)
    steps: list[float] = field(default_factory=list)
    holds: int = 0
    largest_jump: float = 0.0
    flat_share: float = 0.0
    #: Second difference of the position. A smooth pan, or a caster sliding at a
    #: steady rate, has near-zero acceleration; a shadow that hops back and forth
    #: while the scene moves steadily shows up here and nowhere else.
    accelerations: list[float] = field(default_factory=list)

    def reversals(self) -> int:
        """How often the edge turns around: the signature a hop leaves.

        A monotonic pan reverses zero times. Counting sign changes on the
        acceleration rather than on the step is what separates "the edge is
        moving" from "the edge is moving and then coming back".
        """
        signs = [a for a in self.accelerations if abs(a) >= 0.5]
        return sum(1 for i in range(1, len(signs)) if signs[i] * signs[i - 1] < 0)

    def acceleration_peak(self) -> float:
        return max((abs(a) for a in self.accelerations), default=0.0)


@dataclass
class JitterReport:
    """Whether the tracked edge hops, and the floor that decision rests on.

    The verdict is a RATIO against a still recording, never an absolute pixel
    count: the same 2 px hop is invisible on a 4K frame and huge on a 720p one,
    so a threshold in pixels would silently change meaning with resolution.
    """

    verdict: str            # "smooth" | "jittery" | "refused"
    reason: str
    peak: float = 0.0
    reversals: int = 0
    floor: float | None = None

    @property
    def ok(self) -> bool:
        return self.verdict == "smooth"

    def as_dict(self) -> dict:
        return {
            "verdict": self.verdict,
            "reason": self.reason,
            "peak": round(self.peak, 3),
            "reversals": self.reversals,
            "floor": None if self.floor is None else round(self.floor, 3),
        }


def judge_jitter(
    analysis: Analysis,
    *,
    still_floor: float | None = None,
    ratio: float = 5.0,
    min_reversals: int = 3,
) -> JitterReport:
    """Decide whether the tracked edge hops rather than travels.

    Two things have to be true before "jitter" is claimed:

    1. the acceleration must clear a noise floor, and
    2. it must REVERSE several times.

    Both matter. A single sharp acceleration is a scene edit, a cascade switch,
    or one dropped frame -- real, but not the crawl this judges. And a large
    acceleration without a reversal is just fast motion.

    `still_floor` is the acceleration peak measured on a recording where nothing
    moves. Without it the comparison is refused rather than guessed: this tree has
    already produced one "fixed" verdict from a recording that never moved, and an
    absolute threshold would let that happen again.
    """
    edge = analysis.edge
    peak = edge.acceleration_peak()
    reversals = edge.reversals()

    # Two accelerations is the minimum that can contain a reversal at all: with
    # one sample there is nothing for it to disagree with, so a "smooth" verdict
    # would be a statement about the sample count, not about the shadow.
    if len(edge.accelerations) < 2:
        return JitterReport(
            "refused",
            f"{len(edge.accelerations)} acceleration sample(s): a hop is a change of "
            "direction and needs at least two to exist",
        )

    if still_floor is None:
        return JitterReport(
            "refused",
            "no still-recording floor: a peak of "
            f"{peak:.2f} px cannot be called jitter without knowing what this "
            "scene does when nothing moves. Record one with the camera and casters "
            "held still and pass it as --still-floor.",
            peak=peak,
            reversals=reversals,
        )

    if still_floor < 0.0:
        return JitterReport(
            "refused",
            f"the still floor is negative ({still_floor:.2f}), which cannot be a measurement",
            peak=peak,
            reversals=reversals,
            floor=still_floor,
        )

    # A perfectly still recording measures exactly zero, which is the best floor
    # there is, not a refusal. A zero floor means "anything above the pixel
    # quantisation is a real hop", so the test becomes an absolute one: the edge
    # position is an integer column, so a movement smaller than one pixel cannot
    # be told from rounding.
    #
    # Do NOT substitute 1.0 and then multiply by the ratio: that silently raises
    # the bar to 5 px and lets a 4 px hop through, which is exactly the hop this
    # exists to catch.
    effective_floor = still_floor if still_floor > 0.0 else 0.0

    if reversals < min_reversals:
        return JitterReport(
            "smooth",
            f"the edge travels without turning around ({reversals} reversals, "
            f"peak {peak:.2f} px vs floor {still_floor:.2f})",
            peak=peak,
            reversals=reversals,
            floor=still_floor,
        )

    # With a measured floor, a hop is a multiple of it. With a zero floor the
    # only thing between "hop" and "rounding" is the one-pixel grid the edge
    # position lives on, so that is the bar.
    threshold = effective_floor * ratio if effective_floor > 0.0 else 1.0
    if peak <= threshold:
        return JitterReport(
            "smooth",
            f"{reversals} reversals but the hop stays inside the noise bar "
            f"(peak {peak:.2f} vs {threshold:.2f})",
            peak=peak,
            reversals=reversals,
            floor=still_floor,
        )

    scale = peak / effective_floor if effective_floor > 0.0 else peak
    return JitterReport(
        "jittery",
        f"the edge reverses {reversals} times with a peak of {peak:.2f} px, "
        f"{scale:.1f}x the noise floor of {effective_floor:.2f}",
        peak=peak,
        reversals=reversals,
        floor=still_floor,
    )


@dataclass
class Analysis:
    frames: int
    size: tuple[int, int]
    delta: DeltaReport
    edge: EdgeTrack
    dark_share: list[float]

    def as_dict(self) -> dict:
        return {
            "frames": self.frames,
            "size": list(self.size),
            "delta": {
                "moved": self.delta.moved,
                "changed_share": [round(v, 5) for v in self.delta.changed_share],
                "peak_share": round(self.delta.peak_share, 5),
                "peak_frame": self.delta.peak_frame,
            },
            "edge": {
                "rows": list(self.edge.rows),
                "columns": list(self.edge.columns),
                "positions": [round(v, 2) for v in self.edge.positions],
                "steps": [round(v, 2) for v in self.edge.steps],
                "holds": self.edge.holds,
                "largest_jump": round(self.edge.largest_jump, 2),
                "flat_share": round(self.edge.flat_share, 3),
            },
            "dark_share": [round(v, 4) for v in self.dark_share],
        }


def _changed_share(a: np.ndarray, b: np.ndarray, threshold: float) -> float:
    return float(np.count_nonzero(np.abs(a - b) > threshold)) / a.size


def _track_edge(frames: FrameSet, rows: tuple[int, int], columns: tuple[int, int], dark: float) -> EdgeTrack:
    """Follow one bright-to-dark boundary along a horizontal band.

    The band is averaged into one profile per frame, so a single noisy row cannot
    decide the position. The boundary is the steepest negative gradient, searched
    near the previous frame's position; the first frame searches the whole band.
    """
    track = EdgeTrack(rows=rows, columns=columns)
    previous: int | None = None
    for index in range(frames.count()):
        band = frames.luminance(index)[rows[0] : rows[1], columns[0] : columns[1]]
        profile = band.mean(axis=0)
        gradient = np.diff(profile)
        if previous is None:
            position = int(np.argmin(gradient)) + columns[0]
        else:
            window = 6
            low = max(0, previous - columns[0] - window)
            high = min(gradient.size, previous - columns[0] + window + 1)
            position = int(np.argmin(gradient[low:high])) + low + columns[0]
        track.positions.append(float(position))
        if previous is not None:
            track.steps.append(float(position - previous))
        previous = position

    track.holds = sum(1 for step in track.steps if abs(step) < 0.5)
    track.largest_jump = max((abs(step) for step in track.steps), default=0.0)
    track.flat_share = track.holds / len(track.steps) if track.steps else 0.0
    # Second difference: how much the step itself changed. Steady travel keeps
    # this near zero; a hop is a step followed by its own negation.
    track.accelerations = [
        track.steps[i] - track.steps[i - 1] for i in range(1, len(track.steps))
    ]
    return track


def _dark_share(frames: FrameSet, dark_threshold: float) -> list[float]:
    return [float(np.mean(frames.luminance(i) < dark_threshold)) for i in range(frames.count())]


def analyse(
    directory: Path,
    *,
    changed_threshold: float = 6.0,
    rows: tuple[int, int] | None = None,
    columns: tuple[int, int] | None = None,
    dark_threshold: float = 40.0,
) -> Analysis:
    frames = FrameSet.load(directory)
    height, width = frames.luminance(0).shape

    shares: list[float] = []
    previous = frames.luminance(0)
    for index in range(1, frames.count()):
        current = frames.luminance(index)
        shares.append(_changed_share(previous, current, changed_threshold))
        previous = current
    peak_frame = int(np.argmax(shares)) + 1 if shares else 0
    delta = DeltaReport(
        moved=bool(shares and max(shares) > 0.0),
        changed_share=shares,
        peak_share=max(shares) if shares else 0.0,
        peak_frame=peak_frame,
    )

    if rows is None:
        rows = (height // 2, height // 2 + max(1, height // 40))
    if columns is None:
        columns = (width // 8, width - width // 8)

    return Analysis(
        frames=frames.count(),
        size=(width, height),
        delta=delta,
        edge=_track_edge(frames, rows, columns, dark_threshold),
        dark_share=_dark_share(frames, dark_threshold),
    )


def format_report(analysis: Analysis) -> str:
    lines: list[str] = []
    lines.append(f"frames={analysis.frames} size={analysis.size[0]}x{analysis.size[1]}")
    lines.append("")
    lines.append("frame-to-frame change")
    for index, share in enumerate(analysis.delta.changed_share, start=1):
        lines.append(f"  {index-1:>2}->{index:<2} changed={share*100:6.3f}%")
    lines.append(f"  peak={analysis.delta.peak_share*100:.3f}% at frame {analysis.delta.peak_frame}")
    if not analysis.delta.moved:
        lines.append("  WARNING: no frame differs; the motion never reached the renderer")
    lines.append("")
    lines.append("tracked edge")
    lines.append(f"  rows={analysis.edge.rows} columns={analysis.edge.columns}")
    lines.append("  positions: " + " ".join(f"{v:.2f}" for v in analysis.edge.positions))
    lines.append("  steps:     " + " ".join(f"{v:+.2f}" for v in analysis.edge.steps))
    lines.append(
        f"  holds={analysis.edge.holds}/{len(analysis.edge.steps)} "
        f"largest_jump={analysis.edge.largest_jump:.2f}px "
        f"flat_share={analysis.edge.flat_share:.3f}"
    )
    if analysis.edge.accelerations:
        lines.append(
            "  accel:     "
            + " ".join(f"{v:+.2f}" for v in analysis.edge.accelerations[:24])
            + (" ..." if len(analysis.edge.accelerations) > 24 else "")
        )
    lines.append("")
    lines.append("dark share: " + " ".join(f"{v*100:.2f}%" for v in analysis.dark_share))
    return "\n".join(lines)


# ===========================================================================
# A/B: does the patch change what the frame shows?
# ===========================================================================

#: A baseline is a claim that a recording reproduces a defect. It is only a
#: claim until the recording is shown to move the channel under test, so every
#: baseline names the input it drives and the pairing it expects.
@dataclass
class Baseline:
    name: str
    sequence: str
    scene: str
    moves: str          # what the sequence drives: camera, caster, light
    expect_signal: bool  # True: A and B must differ. False: they must not.


#: Measured on this tree. Each row is a recording that was run twice, once with
#: the RenderGraph same-image fix and once without it. The "expect_signal" flag
#: records what the two runs actually produced, so a baseline that silently
#: stops reproducing the defect fails instead of quietly reporting zero.
BASELINES: tuple[Baseline, ...] = (
    Baseline("caster-move", "caster_move", "ShadowCascadeFarther", "caster", True),
    Baseline("camera-teleport", "csm_teleport", "ShadowCascadeFarther", "camera", False),
    Baseline("camera-bigstep", "csm_bigstep", "ShadowCascadeFarther", "camera", False),
    Baseline("light-rotate", "csm_lightsnap", "ShadowCascadeFarther", "light", False),
)


class SignalRefused(Exception):
    """The recording cannot answer the question it was asked. Exit code 2."""

    exit_code = 2


def _frame_paths(directory: Path) -> list[Path]:
    return sorted(Path(directory).glob("frame_*.png"))


def compare_recordings(a: Path, b: Path, *, threshold: float = 8) -> dict:
    """Per-frame differing-pixel counts between two recordings of one sequence.

    Frame 0 is excluded: it is the frame before the first presented image is
    ready, and on this tree it is uninitialised on both sides, so counting it
    would manufacture a difference that is not the patch.
    """
    left = _frame_paths(a)
    right = _frame_paths(b)
    if not left or not right:
        raise SignalRefused(f"no frame_*.png in {a if not left else b}")
    if len(left) != len(right):
        raise SignalRefused(f"recordings hold {len(left)} and {len(right)} frames; compare equal runs")
    counts: list[int] = []
    for index in range(1, len(left)):
        one = np.asarray(Image.open(left[index]).convert("RGB"), dtype=np.int16)
        two = np.asarray(Image.open(right[index]).convert("RGB"), dtype=np.int16)
        if one.shape != two.shape:
            raise SignalRefused(f"frame {index}: {one.shape} versus {two.shape}")
        counts.append(int(np.count_nonzero(np.abs(one - two).max(axis=2) > threshold)))
    return {"frames": len(left), "counts": counts, "peak": max(counts, default=0)}


def motion_floor(directory: Path, *, threshold: float = 6) -> dict:
    """How much the picture moves between frames inside ONE recording.

    This is the control that decides whether a zero in compare_recordings means
    "the patch changed nothing" or "this sequence never moved the channel". A
    still sequence produces a zero floor and cannot support any A/B verdict.
    """
    paths = _frame_paths(directory)
    if len(paths) < 2:
        raise SignalRefused(f"{directory}: need at least two frames")
    steps: list[float] = []
    previous = np.asarray(Image.open(paths[0]).convert("L"), dtype=np.int16)
    for path in paths[1:]:
        current = np.asarray(Image.open(path).convert("L"), dtype=np.int16)
        steps.append(float(np.abs(current - previous).mean()))
        previous = current
    return {"steps": steps, "median": float(np.median(steps)), "peak": max(steps)}


def verdict(name: str, result: dict, floor: dict, expect_signal: bool) -> tuple[bool, str]:
    """Decide one baseline.

    A difference needs no motion to be believed: if the two recordings differ,
    they differ. A ZERO is the claim that needs motion behind it -- on a still
    recording the same pixels are compared frame after frame, so a zero there
    says nothing about whether the patch does anything. That is the refusal.
    """
    peak = result["peak"]
    if peak > 0:
        if expect_signal:
            return True, f"{name}: SIGNAL -- {peak} pixels differ on the busiest frame"
        return False, (f"{name}: CHANGED -- this baseline was expected to show no "
                       f"difference and shows {peak} pixels")
    moved = floor["median"] > 0.05
    if not moved:
        return False, (f"{name}: REFUSED -- the recording is still "
                       f"(median inter-frame change {floor['median']:.4f}) and the two "
                       "recordings are identical; a zero here cannot mean the patch "
                       "changed nothing")
    if expect_signal:
        return False, (f"{name}: REGRESSED -- this baseline reproduced a difference "
                       "before and reports none now")
    return True, f"{name}: NO SIGNAL (expected) -- motion {floor['median']:.3f}, difference 0"


def baselines_main(argv: list[str]) -> int:
    import argparse

    ap = argparse.ArgumentParser(
        prog="shadow baselines",
        description="List the recordings this tree uses to show the RenderGraph fix on screen.")
    args = ap.parse_args(argv)
    print(f"{'name':18s} {'sequence':16s} {'scene':22s} {'drives':8s} expects")
    for baseline in BASELINES:
        print(f"{baseline.name:18s} {baseline.sequence:16s} {baseline.scene:22s} "
              f"{baseline.moves:8s} {'difference' if baseline.expect_signal else 'no difference'}")
    return 0


def ab_main(argv: list[str]) -> int:
    import argparse

    ap = argparse.ArgumentParser(
        prog="shadow ab",
        description="Compare two recordings of one sequence: does the patch show on screen?")
    ap.add_argument("--a", type=Path, required=True, help="Recording without the patch")
    ap.add_argument("--b", type=Path, required=True, help="Recording with the patch")
    ap.add_argument("--name", default="", help="Baseline name, for the verdict line")
    ap.add_argument("--expect-signal", action="store_true",
                    help="Fail when the two recordings are identical")
    ap.add_argument("--threshold", type=int, default=8, help="Per-channel delta that counts as changed")
    args = ap.parse_args(argv)

    try:
        result = compare_recordings(args.a, args.b, threshold=args.threshold)
        floor = motion_floor(args.a)
    except SignalRefused as refused:
        print(f"shadow ab: {refused}")
        return refused.exit_code

    ok, line = verdict(args.name or "ab", result, floor, args.expect_signal)
    print(f"shadow ab: {line}")
    print(f"  frames={result['frames']} peak={result['peak']} "
          f"motion_median={floor['median']:.3f}")
    print("  per-frame differing pixels (frame 1..): "
          + " ".join(str(v) for v in result["counts"]))
    return 0 if ok else 1


def main(argv: list[str], run=None, project: Path | None = None) -> int:
    import argparse

    ap = argparse.ArgumentParser(prog="shadow", description="Analyse a recorded frame sequence.")
    ap.add_argument("verb", choices=["analyse", "ab", "baselines", "trace"],
                    help="What to do with the frames, or read a render-graph trace")
    ap.add_argument("--frames", type=Path, help="Directory holding frame_*.png")
    ap.add_argument("--dark", type=float, default=45.0, help="Luminance below this counts as shadow")
    ap.add_argument(
        "--expected-cascades",
        type=int,
        default=None,
        help="Refuse unless render.json cascades equals this. Mismatch is not a flicker verdict.",
    )
    ap.add_argument("--a", type=Path, help="Recording without the patch (ab verb)")
    ap.add_argument("--b", type=Path, help="Recording with the patch (ab verb)")
    ap.add_argument("--name", default="", help="Baseline name (ab verb)")
    ap.add_argument("--expect-signal", action="store_true", help="Fail when the two recordings are identical (ab verb)")
    ap.add_argument("--threshold", type=int, default=8, help="Per-channel delta that counts as changed (ab verb)")
    ap.add_argument("--log", type=Path, help="Render-graph trace log to read (trace verb)")
    ap.add_argument("--json", action="store_true", help="Machine-readable output (trace verb)")
    ap.add_argument(
        "--still-floor",
        type=float,
        default=None,
        help="Acceleration peak of a recording where nothing moves (analyse verb). "
             "Without it the jitter verdict is refused, not guessed.",
    )
    ap.add_argument(
        "--jitter-ratio",
        type=float,
        default=5.0,
        help="How far above the still floor counts as a hop (analyse verb)",
    )
    args = ap.parse_args(argv)

    if args.verb == "trace":
        # The trace verb takes a log path, not frames; hand it everything after
        # the verb so the frame options above do not intercept the path.
        from ya_tools.diagnostics.shadow import trace
        forwarded = ([str(args.log)] if args.log else list(getattr(args, "rest", []) or []))
        if args.json:
            forwarded.append("--json")
        if not forwarded:
            print("shadow trace: give --log <file> captured with --render-graph-trace")
            return 2
        return trace.main(forwarded)

    if args.verb == "baselines":
        return baselines_main([])

    if args.verb == "ab":
        if args.a is None or args.b is None:
            print("shadow ab: --a and --b are both required")
            return 2
        return ab_main(["--a", str(args.a), "--b", str(args.b), "--name", args.name,
                        "--threshold", str(args.threshold)]
                       + (["--expect-signal"] if args.expect_signal else []))

    if args.frames is None:
        print("shadow: --frames is required")
        return 2

    try:
        sidecar = require_expected_cascades(args.frames, args.expected_cascades)
    except ConfigRefused as refused:
        print(f"shadow: {refused}")
        return refused.exit_code
    if sidecar:
        print(
            "shadow: consumed "
            f"cascades={sidecar.get('cascades')} "
            f"resolution={sidecar.get('resolution')} "
            f"pipeline={sidecar.get('pipeline')} "
            f"framesInFlight={sidecar.get('framesInFlight')} "
            f"waitGpuPerFrame={sidecar.get('waitGpuPerFrame')}"
        )

    frame_set = FrameSet.load(args.frames)
    if frame_set.count() < 2:
        print("shadow: need at least two frames")
        return 2
    analysis = analyse(args.frames, dark_threshold=args.dark)
    print(format_report(analysis))

    jitter = judge_jitter(analysis, still_floor=args.still_floor, ratio=args.jitter_ratio)
    print("")
    print(f"jitter: {jitter.verdict.upper()} -- {jitter.reason}")
    if args.json:
        import json as _json
        print(_json.dumps(jitter.as_dict(), ensure_ascii=False))
    # A refused verdict is neither a pass nor a fail: exit 2 says "this recording
    # could not answer the question", which is what stops a silent scene from
    # being reported as a clean result.
    if jitter.verdict == "refused":
        return 2
    return 0 if jitter.ok else 1
