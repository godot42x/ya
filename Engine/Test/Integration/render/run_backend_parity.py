#!/usr/bin/env python3
"""Capture fixed HelloMaterial frames on both RHIs; requires a built ya-runtime.

Point shadow capture is opt-in (--point-shadows). Both backends can sample cube-array
storage, but GL runs the shadow passes' direct path because it has no indirect draw.

The captured frame needs a warm-up long enough for the scene to settle: with
--warmup 30 (the old hard-coded value) the same binary produced two different
frames across 8 runs, because async asset loading and first-use work were still
in flight at the captured frame. See --warmup for the measurement.
The authored scene is not modified. Repeated captures detect nondeterministic input.
Requires Pillow and numpy. Reports differences; does not assert cross-driver equality.
"""
import argparse
import hashlib

DEFAULT_WARMUP = 400
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import time

import numpy as np
from PIL import Image, ImageDraw


# The backend a run actually brought up, read from a line only that backend prints.
# --render-api names a backend; these lines are the only proof the run obeyed it.
# A stale selector (the YA_RHI env var died in aa641c95b) made both "backends" the
# build default, so every cross-backend number was a backend compared with itself.
BACKEND_MARKERS = {
    "vulkan": "Vulkan instance created successfully",
    "opengl": "GL device up:",
}


def assert_backend(log_path, body, backend):
    """Fail unless the log shows the requested backend came up and the other one did not."""
    markers = {name: marker in body for name, marker in BACKEND_MARKERS.items()}
    if not markers[backend]:
        other = [name for name, seen in markers.items() if seen and name != backend]
        detail = f" (this run brought up {other[0]})" if other else " (no backend marker at all)"
        raise RuntimeError(f"{backend}: --render-api={backend} was not honoured{detail}; see {log_path}")
    for name, seen in markers.items():
        if name != backend and seen:
            raise RuntimeError(
                f"{backend}: log also shows {name} coming up, so the run did not run one backend; "
                f"see {log_path}")


def write_json(path, document):
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


def compare(left, right):
    if left.shape != right.shape:
        raise RuntimeError(f"Extent mismatch: {left.shape} vs {right.shape}")
    delta = np.abs(left.astype(np.int16) - right.astype(np.int16))
    rgb = delta[:, :, :3]
    return {
        "exact_rgba_ratio": float(np.all(delta == 0, axis=2).mean()),
        "exact_rgb_ratio": float(np.all(rgb == 0, axis=2).mean()),
        "rgb_mae_255": float(rgb.mean()),
        "rgb_p95": float(np.percentile(rgb, 95)),
        "rgb_p99": float(np.percentile(rgb, 99)),
        "rgb_max": int(rgb.max()),
        "pixels_rgb_le1_ratio": float(np.all(rgb <= 1, axis=2).mean()),
        "alpha_mae_255": float(delta[:, :, 3].mean()),
        "alpha_max": int(delta[:, :, 3].max()),
    }


def write_visible_diffs(out, left, right):
    delta = np.abs(left[:, :, :3].astype(np.int16) - right[:, :, :3].astype(np.int16))
    error = delta.max(axis=2)
    changed = error > 0
    height, width = changed.shape
    overlay = (left[:, :, :3].astype(np.float32) * 0.35).astype(np.uint8)
    overlay[changed] = (255, 32, 32)
    heatmap = np.full((height, width, 3), 245, dtype=np.uint8)
    heatmap[error == 1] = (220, 170, 0)
    heatmap[(error >= 2) & (error <= 4)] = (255, 110, 0)
    heatmap[error >= 5] = (210, 0, 60)
    captions = {
        "diff-overlay.png": (overlay, f"Red = exact differing RGB pixels: {changed.sum()} / {changed.size}; background dimmed"),
        "diff-heatmap.png": (heatmap, "Max RGB channel difference /255: white=0, gold=1, orange=2..4, red=5+ (categorical colors)"),
    }
    for filename, (pixels, caption) in captions.items():
        image = Image.new("RGB", (width, height + 32), (32, 32, 32))
        image.paste(Image.fromarray(pixels), (0, 32))
        ImageDraw.Draw(image).text((10, 10), caption, fill="white")
        image.save(out / filename)


def capture(root, out, backend, repeat, pipeline, frame, warmup, project, settle_frames):
    output = out / f"{backend}-{repeat}.png"
    if output.exists():
        raise RuntimeError(f"Refusing stale capture: {output}; use a new output directory")
    command = [
        "xmake", "run", "ya-runtime",
        f"--ya-project={project}",
        f"--scene={out / 'fixed.scene.json'}",
        f"--automation-config={out / 'config.json'}",
        # The backend is chosen by --render-api; a YA_RHI env var is ignored since
        # the default backend moved to the build (aa641c95b). Without this the two
        # "backends" both launch the build default and the comparison is a no-op.
        f"--render-api={backend}",
        "--width=960", "--height=640",
        # Both floors apply: the capture waits for the frame index *and* the warmup,
        # then for settle_frames of stable scene, so the exit budget has to cover
        # all three instead of assuming the warmup is skipped.
        f"--exit-after-frame={frame + warmup + 2 * settle_frames + 60}",
        f"--screenshot-frame={frame}",
        f"--screenshot-warmup-frames={warmup}", f"--screenshot-settle-frames={settle_frames}",
        "--screenshot-target=viewport", f"--screenshot={output}",
        # INFO, not warn: the backend identity lines are INFO, and the self-check below
        # has to be able to read which backend actually came up.
        "--max-lifetime-seconds=90", "--log-level=info",
    ]
    started = time.monotonic()
    env = os.environ.copy()
    env.pop("YA_RHI", None)  # stale: the backend is --render-api above
    env.pop("YA_SHADERS_REQUIRE_PREBUILT", None)
    log_path = out / f"{backend}-{repeat}.log"
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log,
                                   stderr=subprocess.STDOUT, start_new_session=os.name != "nt")
        try:
            code = process.wait(timeout=120)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(process.pid)], check=False)
            else:
                os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=10)
            raise RuntimeError(f"{backend} timed out; see {log_path}")
    if code != 0 or not output.is_file():
        raise RuntimeError(f"{backend} exit={code}, screenshot={output.is_file()}; see {log_path}")
    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    assert_backend(log_path, body, backend)
    findings = [line for line in body.splitlines() if any(marker in line for marker in
                ("[Error]", "[ERROR]", "VUID-", "GL_INVALID", "GLD_", "unloadable", "mip generation failed"))]
    # A texture the backend could not take is silently substituted, and a substituted texture is not
    # the asset: two backends that substitute different numbers of them are not rendering the same
    # scene, however close their pixels look. Counted here so the comparison can say so.
    placeholders = sum(1 for line in body.splitlines() if "Using placeholder path" in line)
    with Image.open(output) as image:
        pixels = np.asarray(image.convert("RGBA")).copy()
    if pixels[:, :, :3].std() < 1:
        raise RuntimeError(f"{backend}: blank capture")
    # Wall time matters as much as the frame count: the capture is frame-bounded, not load-bounded, so a
    # machine under load can still be streaming assets at the frame the screenshot is taken from.
    duration = round(time.monotonic() - started, 1)
    return pixels, {"command": command, "pipeline": pipeline, "findings": findings,
                    "duration_seconds": duration,
                    "texture_placeholders": placeholders,
                    "sha256_pixels": hashlib.sha256(pixels.tobytes()).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--pipeline", choices=["deferred", "forward"], default="deferred")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject",
                        help="project to run (default: HelloMaterial)")
    parser.add_argument("--scene", default=None,
                        help="scene json to capture; without it the runner uses the HelloMaterial scene and "
                             "parks its primary camera at the fixed pose the stored baselines were taken with. "
                             "A scene given here keeps its own camera, so the project composition is what gets "
                             "compared")
    parser.add_argument("--frame", type=int, default=90)
    parser.add_argument("--point-shadows", action="store_true",
                        help="enable point-light shadows")
    parser.add_argument("--warmup", type=int, default=DEFAULT_WARMUP,
                        help=f"frames to let async loads, first-use pipelines and the shadow cache settle "
                             f"before the captured frame (default {DEFAULT_WARMUP}): a scene whose assets "
                             f"load asynchronously is NOT settled at frame 90, measured 7/8 identical runs "
                             f"at warmup 30 versus 8/8 at warmup 400")
    parser.add_argument("--settle-frames", type=int, default=20,
                        help="frames the screenshot path waits after the captured frame before reading it "
                             "back (default 20). At 5 the forward + point shadow capture repeated 5 "
                             "pixels off on GL; at 20 it repeats exactly with the cross-backend number "
                             "unchanged, so the window decides whether a repeat describes the renderer or the readback")
    parser.add_argument("--require-deterministic", action="store_true",
                        help="fail unless each backend repeats its own capture bit-identically. A backend "
                             "that cannot repeat itself cannot be compared with another one, and a repeat "
                             "that differs by a few pixels makes every cross-backend number suspect, so this "
                             "turns that from a number to read into a gate.")
    parser.add_argument("--require-cross-above-noise", action="store_true",
                        help="fail unless the cross-backend difference is larger than the worst backend's "
                             "own run-to-run difference. A capture that cannot repeat itself cannot "
                             "attribute a difference to a backend, however small the number looks.")
    parser.add_argument("--require-comparable", action="store_true",
                        help="fail unless both backends substituted the same number of textures. A backend "
                             "that cannot take an asset renders a different scene, so a difference measured "
                             "against it is a capability gap and not a renderer difference -- this turns that "
                             "from a number someone has to notice into a gate.")
    parser.add_argument("--require-identical", action="store_true",
                        help="fail unless the two backends agree bit for bit. Meant for probe scenes whose "
                             "inputs are fixed (no async assets, no shadows): there is no legitimate source of "
                             "a one-channel difference there, so any difference is a renderer difference. "
                             "Use it on the parameter-slot probe to keep the dynamic-offset path honest.")
    parser.add_argument("--point-indirect", choices=["on", "off"], default="on",
                        help="point-shadow draw path: indirect needs compute+storage+drawIndexedIndirect, "
                             "so 'off' forces the direct per-face path on every backend")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source = root / (args.scene or "Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json")
    scene = json.loads(source.read_text(encoding="utf-8"))
    park_camera = args.scene is None
    cameras = 0
    for entity in scene["entities"]:
        components = entity.get("components")
        if components is None:
            # A prefab instance is an override list over a base, not a component map: it has
            # nothing to park and no camera of its own, and rewriting it would change what the
            # instance resolves to.
            continue
        components.pop("LuaScriptComponent", None)
        if "AnimatorComponent" in components:
            components["AnimatorComponent"].update(playing=False, speed=0.0)
        if components.get("CameraComponent", {}).get("bPrimary"):
            if park_camera:
                components["TransformComponent"].update(_position=[0.0, 2.0, 8.0], _rotation=[0.0, 0.0, 0.0])
            cameras += 1
    if cameras != 1:
        raise RuntimeError(f"Expected one primary camera, found {cameras}")
    write_json(out / "fixed.scene.json", scene)
    write_json(out / "config.json", {
        "shadow": {"pointLightEnabled": bool(args.point_shadows),
                   "pointLightUseIndirect": bool(args.point_shadows) and args.point_indirect == "on"},
        "smoke": {"renderPipeline": {"target": args.pipeline, "frame": 1},
                  "renderResolution": {"width": 960, "height": 640, "frame": 1}},
    })
    report = {"pipeline": args.pipeline, "point_shadows": bool(args.point_shadows),
              "project": args.project, "settle_frames": args.settle_frames,
              "source_scene": str(source.relative_to(root)),
              "fixed_camera": park_camera,
              "source_scene_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
              "fixed_scene_sha256": hashlib.sha256((out / "fixed.scene.json").read_bytes()).hexdigest(),
              "captures": {}}
    frames = {}
    for backend in ("vulkan", "opengl"):
        for repeat in (0, 1):
            pixels, info = capture(root, out, backend, repeat, args.pipeline, args.frame, args.warmup,
                                   args.project, args.settle_frames)
            frames[backend, repeat] = pixels
            report["captures"][f"{backend}-{repeat}"] = info
        report[f"{backend}_repeat"] = compare(frames[backend, 0], frames[backend, 1])
    v, g = frames["vulkan", 0], frames["opengl", 0]
    substituted = {backend: max(report["captures"][f"{backend}-{repeat}"]["texture_placeholders"]
                                for repeat in (0, 1))
                   for backend in ("vulkan", "opengl")}
    report["texture_substitution"] = {"placeholders": substituted,
                                     "comparable_inputs": len(set(substituted.values())) == 1}
    # The capture is frame-bounded, so on a loaded machine the frame it reads can be reached before the
    # assets are in. Naming the slow runs keeps that from being read as a renderer difference.
    durations = {name: capture["duration_seconds"] for name, capture in report["captures"].items()}
    report["slow_captures"] = {name: seconds for name, seconds in durations.items() if seconds > 75.0}
    report["healthy"] = not any(capture["findings"] for capture in report["captures"].values())
    report["cross_backend"] = compare(v, g)
    report["extent"] = [v.shape[1], v.shape[0]]
    side = Image.new("RGB", (v.shape[1] * 2, v.shape[0] + 28), (32, 32, 32))
    side.paste(Image.fromarray(v).convert("RGB"), (0, 28))
    side.paste(Image.fromarray(g).convert("RGB"), (v.shape[1], 28))
    draw = ImageDraw.Draw(side)
    draw.text((12, 8), "Vulkan", fill="white")
    draw.text((v.shape[1] + 12, 8), "OpenGL", fill="white")
    side.save(out / "side-by-side.png")
    delta = np.abs(v[:, :, :3].astype(np.int16) - g[:, :, :3].astype(np.int16))
    Image.fromarray(np.clip(delta * 4, 0, 255).astype(np.uint8)).save(out / "diff-x4.png")
    write_visible_diffs(out, v, g)
    write_json(out / "report.json", report)
    print(json.dumps({key: value for key, value in report.items() if key != "captures"}, indent=2))
    # Named lines, because the report holds three comparisons and only one of them is the answer. Twice
    # now a grep for exact_rgb_ratio has picked up a backend's own repeat check and read a 0.9999 scene
    # as the cross-backend result: repeating the label here is cheaper than remembering which is which.
    cross = report["cross_backend"]
    for backend in ("vulkan", "opengl"):
        repeat = report[backend + "_repeat"]
        print(f"REPEAT {backend}: exact={repeat['exact_rgba_ratio']:.6f} max={repeat['rgb_max']}"
              f"  (this backend against its own previous run)")
    print(f"CROSS exact={cross['exact_rgba_ratio']:.6f} max={cross['rgb_max']}"
          f" mae={cross['rgb_mae_255']:.4f}  (vulkan against opengl: this is the answer)")
    print(f"Artifacts: {out}")
    if not report["healthy"]:
        raise SystemExit("Render errors were captured; inspect report.json and logs")
    substitution = report["texture_substitution"]
    if not substitution["comparable_inputs"]:
        print("texture substitution differs between backends: "
              + ", ".join(f"{backend} {count}" for backend, count in substitution["placeholders"].items())
              + " -- the two captures are not the same scene")
    # A cross-backend difference can only be attributed to a backend if it is bigger than what each
    # backend already does against itself. Without this, a 0.0002 self-mismatch gets read as a 0.0002
    # backend difference, which is what happened on the GL line more than once.
    cross_disagreement = 1.0 - report["cross_backend"]["exact_rgba_ratio"]
    noise_disagreement = max(1.0 - report[backend + "_repeat"]["exact_rgba_ratio"]
                             for backend in ("vulkan", "opengl"))
    report["noise_floor"] = {"cross_disagreement": cross_disagreement,
                             "self_disagreement": noise_disagreement,
                             "ratio": (cross_disagreement / noise_disagreement) if noise_disagreement else 0.0}
    if noise_disagreement > 0.0:
        print(f"NOISE: this capture repeats itself to {noise_disagreement:.6f} and the backends differ by"
              f" {cross_disagreement:.6f} ({report['noise_floor']['ratio']:.1f}x the noise)")
    if args.require_cross_above_noise and cross_disagreement <= noise_disagreement:
        raise SystemExit("The cross-backend difference is no larger than this capture's own run-to-run "
                         "noise, so nothing here can be attributed to a backend")
    if args.require_comparable and not substitution["comparable_inputs"]:
        raise SystemExit("Capabilities differ: each backend substituted a different number of textures, "
                         "so a cross-backend ratio here measures the capability gap, not the renderer")
    if args.require_identical and cross_disagreement > 0.0:
        raise SystemExit(f"The backends are not identical: {cross_disagreement:.6f} of the pixels differ "
                         f"(max channel {report['cross_backend']['rgb_max']}). A probe scene has no legitimate "
                         "source for that, so it is a renderer difference")
    if args.require_deterministic:
        # A backend that repeats itself differently cannot be compared with another one: the
        # cross-backend number would then mix driver-independent differences with run-to-run noise.
        unstable = []
        for backend in ("vulkan", "opengl"):
            ratio = report[backend + "_repeat"]["exact_rgba_ratio"]
            if ratio < 1.0:
                unstable.append(f"{backend}: repeat exact ratio {ratio:.6f}")
        if unstable:
            raise SystemExit("Capture is not deterministic -- " + "; ".join(unstable))


if __name__ == "__main__":
    main()
