#!/usr/bin/env python3
"""Capture the deferred SSAO frame with the blur off and on; report what changed.

The blur is a runtime setting, not a build-time branch, so one binary produces both
frames: the runtime config document (`Engine/Saved/Config/Runtime.json`, the one the
editor's runtime render settings write) carries `render.deferred.ssao.blur`. The
script swaps that key, captures a settled frame per state, and reports the pixel delta
plus the high-frequency energy each state leaves in the pixels the switch moved --
a blur that removes the sampling noise has to lower it, and an edge-erasing blur shows
up as the same number collapsing towards zero.

The capture has to wait for the scene, not just for the frame counter: a non-zero
`--screenshot-frame` makes the app ignore `--screenshot-warmup-frames` and shoot the
first stable tick, which lands before the scene's async *texture* decode finishes in
roughly a third of runs. That is not a rendering bug -- the same prop renders with its
normal map a moment later -- but it moves the frame by ~8/255, an order of magnitude
more than the blur (0.44), so a comparison taken that way attributes asset timing to
the renderer. This script therefore defaults to `--frame 0` (warmup, then the first
stable tick) and `--require-deterministic` (every repeat of one state must be
bit-identical). Both modes can be exercised: `--frame 90` reproduces the old race.

Requires Pillow and numpy, and a built ya-runtime.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import subprocess

import numpy as np
from PIL import Image, ImageDraw

DEFAULT_WARMUP = 400
# An SSAO/light comparison on this scene moves the frame by ~0.4-0.9/255; a capture
# that differs from the SSAO-disabled reference by more than this is showing a
# different scene state (an async asset that had not landed yet), not more occlusion.
WORLD_MISMATCH_MAE = 3.0
RUNTIME_CONFIG = Path("Engine/Saved/Config/Runtime.json")
BLUR_KEY_PATH = ("render", "deferred", "ssao", "blur")


def write_json(path, document):
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


def set_nested(document, keys, value):
    node = document
    for key in keys[:-1]:
        node = node.setdefault(key, {})
    node[keys[-1]] = value


def remove_key(document, keys):
    """Drop one leaf, leaving every other setting the file carries untouched."""
    node = document
    for key in keys[:-1]:
        node = node.get(key) if isinstance(node, dict) else None
        if not isinstance(node, dict):
            return
    if isinstance(node, dict):
        node.pop(keys[-1], None)


def luma(pixels):
    return pixels[:, :, :3].astype(np.float32) @ np.array([0.299, 0.587, 0.114], dtype=np.float32)


def high_frequency_energy(mask, pixels):
    """Mean absolute Laplacian and gradient of luma inside *mask*."""
    values = luma(pixels)
    laplacian = np.abs(4.0 * values[1:-1, 1:-1]
                       - values[:-2, 1:-1] - values[2:, 1:-1]
                       - values[1:-1, :-2] - values[1:-1, 2:])
    gradient = 0.5 * (np.abs(np.diff(values, axis=1)).mean() + np.abs(np.diff(values, axis=0)).mean())
    inner = mask[1:-1, 1:-1]
    selected = laplacian[inner] if inner.any() else laplacian.reshape(-1)
    return {
        "laplacian_mae": float(selected.mean()),
        "laplacian_p99": float(np.percentile(selected, 99)),
        "gradient_mae": float(gradient),
        "pixels": int(mask.sum()),
    }


def compare(left, right):
    delta = np.abs(left[:, :, :3].astype(np.int16) - right[:, :, :3].astype(np.int16))
    return {
        "exact_rgb_ratio": float(np.all(delta == 0, axis=2).mean()),
        "changed_pixel_ratio": float(np.any(delta != 0, axis=2).mean()),
        "rgb_mae_255": float(delta.mean()),
        "rgb_p95": float(np.percentile(delta, 95)),
        "rgb_max": int(delta.max()),
    }


def write_diff_images(out, off_pixels, on_pixels):
    delta = np.abs(off_pixels[:, :, :3].astype(np.int16) - on_pixels[:, :, :3].astype(np.int16))
    error = delta.max(axis=2)
    changed = error > 0
    height, width = changed.shape
    overlay = (off_pixels[:, :, :3].astype(np.float32) * 0.35).astype(np.uint8)
    overlay[changed] = (255, 32, 32)
    heatmap = np.full((height, width, 3), 245, dtype=np.uint8)
    heatmap[error == 1] = (220, 170, 0)
    heatmap[(error >= 2) & (error <= 4)] = (255, 110, 0)
    heatmap[error >= 5] = (210, 0, 60)
    for filename, (pixels, caption) in {
        "blur-diff-overlay.png": (overlay, f"Red = pixels the blur changed: {changed.sum()} / {changed.size}"),
        "blur-diff-heatmap.png": (heatmap, "Max RGB channel difference /255: white=0, gold=1, orange=2..4, red=5+"),
    }.items():
        image = Image.new("RGB", (width, height + 32), (32, 32, 32))
        image.paste(Image.fromarray(pixels), (0, 32))
        ImageDraw.Draw(image).text((10, 10), caption, fill="white")
        image.save(out / filename)

    side = Image.new("RGB", (width * 2, height + 28), (32, 32, 32))
    side.paste(Image.fromarray(off_pixels[:, :, :3]).convert("RGB"), (0, 28))
    side.paste(Image.fromarray(on_pixels[:, :, :3]).convert("RGB"), (width, 28))
    draw = ImageDraw.Draw(side)
    draw.text((12, 8), "ssao blur off", fill="white")
    draw.text((width + 12, 8), "ssao blur on", fill="white")
    side.save(out / "blur-side-by-side.png")


def capture(root, out, label, args):
    output = out / f"ssao-blur-{label}.png"
    if output.exists():
        raise RuntimeError(f"Refusing stale capture: {output}; use a new output directory")
    automation_config = out / ("config-ssao-off.json" if label == "ssao-reference" else "config.json")
    command = [
        "xmake", "run", "ya-runtime",
        f"--ya-project={args.project}",
        f"--scene={out / 'fixed.scene.json'}",
        f"--automation-config={automation_config}",
        f"--width={args.width}", f"--height={args.height}",
        # --screenshot-frame is a *minimum* host tick and takes precedence over
        # --screenshot-warmup-frames in the app: with a non-zero tick the warmup
        # counter is skipped entirely, so the capture happens as soon as the scene
        # stability predicate holds. 0 means "warmup frames, then the first stable
        # tick", which is the mode that actually lets async texture decode finish.
        f"--exit-after-frame={max(args.frame, 1) + args.warmup + 2 * args.settle_frames + 60}",
        f"--screenshot-frame={args.frame}",
        f"--screenshot-warmup-frames={args.warmup}",
        f"--screenshot-settle-frames={args.settle_frames}",
        "--screenshot-target=viewport", f"--screenshot={output}",
        "--max-lifetime-seconds=180", f"--log-level={args.log_level}",
    ]
    env = os.environ.copy()
    env["YA_RHI"] = args.backend
    env.pop("YA_SHADERS_REQUIRE_PREBUILT", None)
    log_path = out / f"ssao-blur-{label}.log"
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log,
                                   stderr=subprocess.STDOUT, start_new_session=os.name != "nt")
        try:
            code = process.wait(timeout=180)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(process.pid)], check=False)
            else:
                os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=10)
            raise RuntimeError(f"{state} timed out; see {log_path}")
    if code != 0 or not output.is_file():
        raise RuntimeError(f"{state} exit={code}, screenshot={output.is_file()}; see {log_path}")
    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    findings = [line for line in body.splitlines() if any(marker in line for marker in
                ("[Error]", "[ERROR]", "VUID-", "GL_INVALID", "GLD_", "unloadable", "mip generation failed"))]
    # The capture lands on the first tick that is both past --frame and part of a
    # stable run, so which frame it is explains a frame-dependent difference.
    tick_match = re.search(r"Automation requested screenshot at frame (\d+)", body)
    capture_tick = int(tick_match.group(1)) if tick_match else None
    # The probed tick is the interesting one: the last ticks before exit describe a
    # frame nobody looks at.
    probe_lines = [line for line in body.splitlines()
                   if (("[SSAOProbe]" in line and (capture_tick is None or f"tick={capture_tick} " in line))
                       or "[LightProbe]" in line)]
    with Image.open(output) as image:
        pixels = np.asarray(image.convert("RGBA")).copy()
    if pixels[:, :, :3].std() < 1:
        raise RuntimeError(f"{label}: blank capture")
    return pixels, {"command": command, "findings": findings,
                    "capture_tick": capture_tick,
                    "probe_lines": probe_lines[-8:],
                    "sha256_pixels": hashlib.sha256(pixels.tobytes()).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--backend", default="vulkan", choices=["vulkan", "opengl"])
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--scene", default=None,
                        help="scene json to capture; without it the HelloMaterial scene is parked at "
                             "the fixed camera the stored baselines use")
    parser.add_argument("--frame", type=int, default=0,
                        help="minimum host tick before the capture (default 0 = use --warmup and the "
                             "scene stability wait). A non-zero tick bypasses --warmup in the app, which "
                             "is how a capture lands before async texture decode finishes")
    parser.add_argument("--width", type=int, default=960)
    parser.add_argument("--height", type=int, default=640)
    parser.add_argument("--warmup", type=int, default=DEFAULT_WARMUP)
    parser.add_argument("--settle-frames", type=int, default=20)
    parser.add_argument("--repeat", type=int, default=1,
                        help="captures per state (default 1). With more than one, identical frames are grouped "
                             "and counted, which is what turns 'the frame varies sometimes' into a rate")
    parser.add_argument("--require-deterministic", action="store_true",
                        help="fail unless every repeat of one state is bit-identical. Without it a run-to-run "
                             "difference is indistinguishable from the blur's effect")
    parser.add_argument("--ssao-reference", action="store_true",
                        help="also capture one frame with smoke.deferred.ssao.enabled=false and classify every "
                             "capture against it: a frame that matches it lost the SSAO effect entirely")
    parser.add_argument("--log-level", default="warn",
                        help="ya-runtime log level for the captures (info keeps the SSAO/Light probes)")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    source = root / (args.scene or "Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json")
    scene = json.loads(source.read_text(encoding="utf-8"))
    park_camera = args.scene is None
    cameras = 0
    for entity in scene["entities"]:
        components = entity["components"]
        components.pop("LuaScriptComponent", None)
        if "SkeletonAnimatorComponent" in components:
            components["SkeletonAnimatorComponent"].update(_playing=False, _speed=0.0)
        if components.get("CameraComponent", {}).get("bPrimary"):
            if park_camera:
                components["TransformComponent"].update(_position=[0.0, 2.0, 8.0], _rotation=[0.0, 0.0, 0.0])
            cameras += 1
    if cameras != 1:
        raise RuntimeError(f"Expected one primary camera, found {cameras}")
    write_json(out / "fixed.scene.json", scene)
    base_config = {
        "smoke": {"deferred": {"ssao": {"enabled": True}},
                  "renderPipeline": {"target": "deferred", "frame": 1},
                  "renderResolution": {"width": args.width, "height": args.height, "frame": 1}},
    }
    write_json(out / "config.json", base_config)
    ssao_off_config = json.loads(json.dumps(base_config))
    ssao_off_config["smoke"]["deferred"]["ssao"]["enabled"] = False
    write_json(out / "config-ssao-off.json", ssao_off_config)

    runtime_config = root / RUNTIME_CONFIG
    saved_config = runtime_config.read_text(encoding="utf-8") if runtime_config.is_file() else None
    report = {
        "backend": args.backend,
        "project": args.project,
        "source_scene": str(source.relative_to(root)),
        "fixed_camera": park_camera,
        "warmup": args.warmup,
        "frame": args.frame,
        "settle_frames": args.settle_frames,
        "captures": {},
    }
    frames = {}
    repeats = max(2 if args.require_deterministic else 1, args.repeat)
    try:
        if args.ssao_reference:
            reference, reference_info = capture(root, out, "ssao-reference", args)
            report["captures"]["ssao-reference"] = reference_info
            report["ssao_reference_sha256"] = reference_info["sha256_pixels"]
        for state, enabled in (("off", False), ("on", True)):
            # Merge into whatever the document holds now: the run before this one
            # may have persisted settings of its own.
            document = {}
            if runtime_config.is_file():
                document = json.loads(runtime_config.read_text(encoding="utf-8"))
            elif saved_config:
                document = json.loads(saved_config)
            set_nested(document, BLUR_KEY_PATH, enabled)
            runtime_config.parent.mkdir(parents=True, exist_ok=True)
            write_json(runtime_config, document)
            for index in range(repeats):
                label = state if repeats == 1 else f"{state}-{index + 1}"
                pixels, info = capture(root, out, label, args)
                info["ssao_effect_mae"] = (float(np.abs(pixels[:, :, :3].astype(np.int16)
                                                       - reference[:, :, :3].astype(np.int16)).mean())
                                           if args.ssao_reference else None)
                frames[label] = pixels
                report["captures"][label] = info
    finally:
        # Hand the document back without the probe key. Restoring the bytes read at
        # startup would also discard whatever the run itself persisted there.
        if runtime_config.is_file():
            try:
                document = json.loads(runtime_config.read_text(encoding="utf-8"))
            except json.JSONDecodeError:
                document = {}
            remove_key(document, BLUR_KEY_PATH)
            write_json(runtime_config, document)
        elif saved_config is not None:
            write_json(runtime_config, json.loads(saved_config))

    # Group each state's repeats by exact pixels: one variant means the state is
    # reproducible, more than one means the run -- not the switch -- moved it.
    off_pixels = [pixels for label, pixels in frames.items() if label.startswith("off")]
    on_pixels  = [pixels for label, pixels in frames.items() if label.startswith("on")]
    off, on    = off_pixels[0], on_pixels[0]
    report["variants"] = {}
    mismatched = 0
    for state, captures in (("off", off_pixels), ("on", on_pixels)):
        groups = []
        for pixels in captures:
            for group in groups:
                if np.array_equal(group["pixels"], pixels):
                    group["count"] += 1
                    break
            else:
                groups.append({"pixels": pixels, "count": 1})
        report["variants"][state] = [{"count": group["count"],
                                      "sha256_pixels": hashlib.sha256(group["pixels"].tobytes()).hexdigest()}
                                     for group in groups]
        if args.ssao_reference:
            # The AO term is worth ~0.9/255 on this camera, so anything an order of
            # magnitude larger than that is not "more occlusion": the capture and
            # the reference are describing different scene states (asset timing).
            for label, pixels in report["captures"].items():
                if label.startswith(state) and pixels.get("ssao_effect_mae") is not None:
                    if pixels["ssao_effect_mae"] > WORLD_MISMATCH_MAE:
                        pixels["world_mismatch"] = True
                        mismatched += 1
    report["world_mismatch_captures"] = mismatched if args.ssao_reference else None
    delta = compare(off, on)
    changed = np.any(np.abs(off[:, :, :3].astype(np.int16) - on[:, :, :3].astype(np.int16)) != 0, axis=2)
    report["off_vs_on"] = delta
    report["energy_in_changed_pixels"] = {
        "off": high_frequency_energy(changed, off),
        "on": high_frequency_energy(changed, on),
    }
    report["healthy"] = not any(capture["findings"] for capture in report["captures"].values())
    if args.require_deterministic:
        unstable = {state: len(groups) for state, groups in report["variants"].items() if len(groups) > 1}
        if unstable:
            raise SystemExit(f"capture is not deterministic: {unstable} variants; see {out}")
    write_diff_images(out, off, on)
    write_json(out / "report.json", report)
    summary = {key: value for key, value in report.items() if key not in ("captures", "variants")}
    summary["captures"] = {label: {key: value for key, value in info.items() if key != "command"}
                           for label, info in report["captures"].items()}
    summary["variants"] = report["variants"]
    print(json.dumps(summary, indent=2))
    print(f"Artifacts: {out}")
    if not report["healthy"]:
        raise SystemExit("Render errors were captured; inspect report.json and logs")


if __name__ == "__main__":
    main()
