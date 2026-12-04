"""Render one scene once and hand back its screenshot, with the recipe that produced it.

A screenshot is only evidence if the next one can be taken the same way. The window size, the
scene, the pipeline and the frame are all part of the answer, so this command pins them, says
what it ran, and refuses to call a run successful when the picture is not there.

The size asymmetry is why the report prints both numbers: a window request of 2560x1440 came
back as a 2940x1608 shot on this machine, and a baseline taken at one size silently stops
being comparable to a shot taken at the other.
"""

from __future__ import annotations

import collections
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from . import image_diff

PIPELINES = ("deferred", "forward")
# The runtime's tier default, mirrored here only to name it in the recipe: a compatible backend
# (no SSBO, no compute, no push-constant stage) starts on forward, everything else on deferred. The
# run always receives --pipeline, so what the report prints is what ran.
DEFAULT_PIPELINE = {"opengl": "forward", "vulkan": "deferred"}
# The backends a shot can ask for. The engine's own default is the first one, so a recipe that does
# not name a backend is the run that existed before the flag did.
RENDER_APIS = ("vulkan", "opengl")

#: Tick delta every shot advances by, in seconds. A pinned frame number only means the same
#: image if the time it renders is pinned too: the runtime otherwise takes its delta from the
#: wall clock, so two processes reach the same frame with different animation phases.
DEFAULT_FIXED_DT = 1.0 / 60.0


@dataclass(frozen=True)
class Recipe:
    project: Path | None
    scene: Path | None
    output: Path
    pipeline: str
    width: int | None
    height: int | None
    frame: int
    settle: int
    render_api: str = RENDER_APIS[0]
    render_tier: str = ""
    fixed_dt: float = DEFAULT_FIXED_DT
    # True when --pipeline was passed. A recipe that named a tier instead lets the runtime's tier
    # decide, so the shot exercises the tier rather than overriding it with a backend default.
    pipeline_explicit: bool = True


def pipeline_for(render_api: str, requested: str | None) -> str:
    """The pipeline a recipe means: what was asked for, else the backend's tier default.

    The pipeline has to be decided before the first build, so it is a command-line fact of the run,
    not a switch staged for a later frame: on a backend that cannot build one of them, that frame
    never arrives.
    """
    if requested is not None:
        return requested
    return DEFAULT_PIPELINE[render_api]


def engine_args(recipe: Recipe) -> list[str]:
    """The full runtime command line, in one place so a printed recipe is the recipe."""
    arguments: list[str] = ["--render-api", recipe.render_api]
    # A recipe that named a tier has said which pipeline it expects; filling in the backend default
    # here would overwrite the thing under test and make the tier look like it changes nothing.
    if recipe.pipeline_explicit or not recipe.render_tier:
        arguments += ["--pipeline", recipe.pipeline or pipeline_for(recipe.render_api, None)]
    if recipe.render_tier:
        arguments += ["--render-tier", recipe.render_tier]
    scene = resolve_scene(recipe)
    if scene is not None:
        arguments += ["--scene", str(scene)]
    if recipe.width is not None:
        arguments += ["--width", str(recipe.width)]
    if recipe.height is not None:
        arguments += ["--height", str(recipe.height)]
    if recipe.fixed_dt > 0:
        arguments += ["--fixed-dt", f"{recipe.fixed_dt:.6f}"]
    arguments += [
        "--screenshot", str(recipe.output),
        "--screenshot-frame", str(recipe.frame),
        "--screenshot-strict-tick",
        "--exit-after-frame", str(recipe.frame + recipe.settle),
        "--log-level", "warn",
    ]
    return arguments


def resolve_scene(recipe: Recipe) -> Path | None:
    """The scene file the runtime will actually load, or a refusal naming where we looked.

    A scene path the runtime cannot find is not an error it reports: it starts, renders an
    empty frame, and hands back a black screenshot that looks like a finding. That is why the
    existence check belongs here, before the run.
    """
    if recipe.scene is None:
        return None
    candidate = recipe.scene.expanduser()
    roots = [Path.cwd()]
    if recipe.project is not None:
        roots.append(recipe.project.parent)
    looked: list[Path] = []
    for root in roots:
        along = candidate if candidate.is_absolute() else root / candidate
        looked.append(along.resolve())
        if along.exists():
            return along.resolve()
    unique = list(dict.fromkeys(looked))
    raise SystemExit("shot: scene not found; looked at " + " and ".join(str(path) for path in unique))


def take(recipe: Recipe, run) -> image_diff.Image:
    """Run the runtime until the screenshot lands, then read what it wrote.

    The runner is passed in rather than imported: this module describes a shot, the CLI owns
    the build and the lease it runs under.
    """
    recipe.output.parent.mkdir(parents=True, exist_ok=True)
    if recipe.output.exists():
        recipe.output.unlink()
    result = run(engine_args(recipe))
    if result is not None and result.returncode != 0:
        raise SystemExit(f"shot: the runtime exited {result.returncode} ({recipe.output} not trusted)")
    if not recipe.output.exists():
        raise SystemExit(f"shot: the runtime exited without writing {recipe.output}")
    return image_diff.read_png(recipe.output)




#: A line that repeats more often than this in one shot is not an event, it is a loop: the log file
#: stops being readable and the message that mattered is lost inside it. Eight is above every
#: legitimate repeat this tree produces in a 60-frame run (the startup warnings top out at six).
REPEAT_THRESHOLD = 8


_ANSI = re.compile(r"\x1b\[[0-9;]*m")
_DIGITS = re.compile(r"\b\d+\b")


def _normalise(line: str) -> str:
    return _DIGITS.sub("N", _ANSI.sub("", line)).strip()[:160]


def log_census(text: str, threshold: int = REPEAT_THRESHOLD) -> list[tuple[int, str]]:
    """Lines that repeat more than `threshold` times, worst first.

    Normalised before counting: the frame number and the byte count differ on every line, so a
    literal comparison would find every per-frame log unique and call the run clean.
    """
    counts = collections.Counter(_normalise(line) for line in text.splitlines() if line.strip())
    return [(count, line) for line, count in counts.most_common() if count > threshold]


def report_log(text: str, threshold: int = REPEAT_THRESHOLD) -> list[tuple[int, str]]:
    """Print the census and hand the offenders back, so the caller decides whether they are fatal."""
    offenders = log_census(text, threshold)
    if not offenders:
        print(f"shot: log census: no line repeats more than {threshold} times in this run")
        return []
    print(f"shot: log census: {len(offenders)} line(s) repeat more than {threshold} times in this run",
          file=sys.stderr)
    for count, line in offenders[:5]:
        print(f"shot:   {count}x  {line}", file=sys.stderr)
    print("shot: a line that repeats every frame belongs behind a gate or out of the loop; "
          "`--strict-logs` makes this fatal", file=sys.stderr)
    return offenders


def report(recipe: Recipe, shot: image_diff.Image) -> None:
    stats = image_diff.stats(shot)
    print(f"shot: {recipe.output} {shot.width}x{shot.height} mean={stats.mean:.2f} max={stats.maximum:.0f}"
          f" backend={recipe.render_api} pipeline={recipe.pipeline} frame={recipe.frame}")
    if stats.maximum == 0:
        print("shot: the shot is entirely black; nothing was rendered into it, so it is not evidence "
              "of anything (check the scene, the camera, and the pipeline switch)", file=sys.stderr)
    if recipe.width is not None and recipe.height is not None:
        if (shot.width, shot.height) != (recipe.width, recipe.height):
            # The window is created at the requested logical size with HIGH_PIXEL_DENSITY, so the
            # shot is the drawable: on a 2x display a 1280x720 request comes back as 2560x1440.
            # That is the machine, not the renderer, and both backends get it -- so it is stated
            # with its factor rather than raised as a mismatch. A non-uniform factor still warns:
            # it means the window was clamped or the surface does not follow the drawable.
            scale_x = shot.width / recipe.width
            scale_y = shot.height / recipe.height
            if abs(scale_x - scale_y) <= 0.01 and scale_x >= 1.0:
                print(f"shot: requested {recipe.width}x{recipe.height}, produced {shot.width}x{shot.height} "
                      f"(display scale {scale_x:.2f})")
            else:
                print(f"shot: asked for a {recipe.width}x{recipe.height} window and got a "
                      f"{shot.width}x{shot.height} shot; a baseline must be taken at the size you compare "
                      "against (pass the same --width/--height on both sides)", file=sys.stderr)


def compare(recipe: Recipe, shot: image_diff.Image, baseline: Path, max_ratio: float | None,
            heatmap: Path | None, as_json: bool) -> int:
    before = image_diff.read_png(baseline)
    result = image_diff.diff(before, shot)
    if heatmap is not None:
        image_diff.write_heatmap(heatmap, before, shot)
    if as_json:
        print(json.dumps({
            "baseline": str(baseline),
            "shot": str(recipe.output),
            "renderAPI": recipe.render_api,
            "width": result.width,
            "height": result.height,
            "changed": result.changed,
            "ratio": result.ratio,
            "maxDelta": result.max_delta,
            "box": None if result.box is None else [result.box.left, result.box.top,
                                                    result.box.right, result.box.bottom],
        }, ensure_ascii=False))
    else:
        print(image_diff.describe(result))
    if max_ratio is not None and result.ratio > max_ratio:
        print(f"shot: {100 * result.ratio:.3f}% of pixels differ from the baseline, "
              f"budget {100 * max_ratio:.3f}%", file=sys.stderr)
        return 1
    return 0
