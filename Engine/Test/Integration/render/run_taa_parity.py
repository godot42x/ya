#!/usr/bin/env python3
"""Capture Deferred TAA off/on and report what the switch actually changed.

TAA is a runtime setting, not a build-time branch: one binary produces both
frames through an automation override -- the anti-aliasing mode's own key
("smoke.antialiasing") when a caller states it, or the legacy bool it replaced
("smoke.deferred.taa.enabled"), which also keeps that compatibility path
exercised. Every report section below is one of the acceptance criteria for R-01:

  determinism   the same scene captured twice per state must be bit-identical
  aa            the resolved image has less edge energy without losing sharpness
  convergence   more history gets closer to a supersampled reference
  invalidation  a resize drops the history instead of smearing the old framing

The capture resolution is 480x320 on purpose: 960x640 SIGKILLs this host (the
Vulkan driver allocates more than the machine can hold), so the supersampled
reference is rendered at 720x480 (2.25x) and box-filtered down instead.

Every capture runs the app from the repo root with the Vulkan SDK on
DYLD_LIBRARY_PATH, which is what "xmake run" would do for a built tree.
"""
import argparse
import hashlib
import json
import os
import re
import signal
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

# TAA keeps a picture of the previous frames, so its capture is only bit-exact
# once the history has forgotten *when* the scene's async texture/mip work
# finished. Measured on the HelloMaterial scene: a 90-frame warmup left a 1-LSB
# trace on 108/153600 pixels between two runs, and 460 frames are identical.
DEFAULT_WARMUP = 460
DEFAULT_SETTLE = 10
# The early capture of the convergence section is deliberately short: it is the
# "not converged yet" side of the comparison.
EARLY_WARMUP = 40
RUNTIME_CONFIG = Path("Engine/Saved/Config/Runtime.json")
TAA_KEY_PATH = ("render", "deferred", "taaEnabled")
# A pixel counts as "moved by the switch" beyond this much colour.
DIFF_THRESHOLD = 8


def write_json(path, document):
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


def remove_key(document, keys):
    node = document
    for key in keys[:-1]:
        node = node.get(key) if isinstance(node, dict) else None
        if not isinstance(node, dict):
            return
    if isinstance(node, dict):
        node.pop(keys[-1], None)


def sdk_library_dir(root):
    for sdk in sorted((root / "Engine/ThirdParty/VulkanSDK").glob("*/macOS/lib"), reverse=True):
        if (sdk / "libvulkan.1.dylib").is_file():
            return sdk
    return None


def runtime_binary(root, mode):
    return root / "build" / "macosx" / "arm64" / mode / "ya-runtime"


TELEPORT_SCRIPT = """local ScriptBase = require "ScriptBase"

-- Test fixture: move the camera once, mid-run, so a temporal effect has to cope
-- with a view that no longer matches the picture it kept. Written by
-- run_taa_parity.py; not content of the example project.
local Script = ScriptBase:new()

function Script:onInit()
    self.updates = 0
end

function Script:onUpdate(dt)
    self.updates = (self.updates or 0) + 1
    if self.updates == __UPDATE__ then
        local transform = self.entity and self.entity:getTransform()
        if transform then
            transform:setPosition(Vec3.new(__POSITION__))
            log:info("[TaaTeleport] camera moved on update " .. tostring(self.updates))
        end
    end
end

return Script
"""


def write_teleport_script(out, update, position):
    path = out / "taa-teleport-camera.lua"
    path.write_text(
        TELEPORT_SCRIPT.replace("__UPDATE__", str(update))
        .replace("__POSITION__", ", ".join(f"{value:.3f}" for value in position)),
        encoding="utf-8")
    return path


def fixed_scene(root, source, out, *, camera_position, name="fixed.scene.json",
                teleport_script=None, drop_sky=True):
    """The source scene, minus everything that would make a capture differ run to run.

    Four edits, each removing one source of variation from a comparison:

      camera         parked at a known position (async script timing, input)
      animation      pinned, so a clip cannot advance between two captures
      project scripts dropped, so the capture measures the renderer
      skybox         dropped, so the background is a clear colour

    The skybox is the one that is not obvious: its cubemap is sampled with
    derivative-selected mips, so a 720x480 render and a 480x320 render of "the
    same sky" do not average down to the same pixels (measured: 135/255 p95 in
    the sky, 2/255 below the horizon). A flat background is resolution
    independent, which is what makes the supersampled reference comparable. The
    EnvironmentLighting entity stays: it still lights the geometry.
    """
    scene = json.loads(source.read_text(encoding="utf-8"))
    cameras = 0
    entities = []
    for entity in scene["entities"]:
        components = entity["components"]
        components.pop("LuaScriptComponent", None)
        if "AnimatorComponent" in components:
            components["AnimatorComponent"].update(playing=False, speed=0.0)
        if drop_sky and "SkyboxComponent" in components:
            continue
        if components.get("CameraComponent", {}).get("bPrimary"):
            components["TransformComponent"].update(
                _position=list(camera_position), _rotation=[0.0, 0.0, 0.0])
            if teleport_script is not None:
                components["LuaScriptComponent"] = {
                    "scripts": [{"enabled": True, "scriptPath": str(teleport_script)}]}
            cameras += 1
        entities.append(entity)
    scene["entities"] = entities
    if cameras != 1:
        raise RuntimeError(f"expected one primary camera, found {cameras}")
    path = out / name
    write_json(path, scene)
    return path


def automation_config(out, name, *, taa=None, aa_mode=None, width, height, frame=1,
                      resolution_switch=None, extra=None):
    deferred = {"ssao": {"enabled": True}}
    if aa_mode is not None:
        # The mode key (off|fxaa|taa). The bool below is what it replaced and is
        # still read when the mode is absent, so the older sections keep using it
        # -- which also keeps the compatibility path exercised.
        document_mode = {"deferred": deferred}
        document_mode_extra = aa_mode
    else:
        # The legacy bool is written only when a caller states it: writing a
        # default `false` would be an explicit "no TAA" and would override a
        # mode the config file already names.
        document_mode = ({"deferred": dict(deferred, taa={"enabled": bool(taa)})}
                         if taa is not None else {"deferred": deferred})
        document_mode_extra = None
    document = {
        "smoke": {
            **document_mode,
            "renderPipeline": {"target": "deferred", "frame": frame},
            "renderResolution": {"width": width, "height": height},
        },
    }
    if document_mode_extra is not None:
        document["smoke"]["antialiasing"] = document_mode_extra
    if extra:
        document["smoke"].update(extra)
    if resolution_switch is not None:
        # A render-resolution change at a tick is a View resize, not a window
        # resize: the View extent changes and TAA history has to notice. The plan
        # carries one such change, which is all a before/after capture needs.
        document["smoke"]["renderResolution"] = dict(resolution_switch)
    path = out / f"config-{name}.json"
    write_json(path, document)
    return path


def capture(root, out, label, args, *, taa=None, width, height, scene,
            warmup=None, settle=None, frame=0, resolution_switch=None, log_level="info",
            aa_mode=None, extra=None, allow_vuid_containing=(), allow_flat=False):
    output = out / f"{label}.png"
    if output.exists():
        raise RuntimeError(f"refusing to overwrite a capture: {output}")

    config = automation_config(out, label, taa=taa, aa_mode=aa_mode, width=width,
                               height=height, resolution_switch=resolution_switch,
                               extra=extra)
    warmup = DEFAULT_WARMUP if warmup is None else warmup
    settle = DEFAULT_SETTLE if settle is None else settle
    command = [
        str(runtime_binary(root, args.mode)),
        f"--ya-project={args.project}",
        f"--scene={scene}",
        f"--automation-config={config}",
        f"--width={width}", f"--height={height}",
        # --screenshot-frame is a minimum host tick; 0 means "warmup frames, then
        # the first stable tick", which is the mode that lets async texture
        # decode finish before the shutter.
        f"--exit-after-frame={max(frame, 1) + warmup + 2 * settle + 60}",
        f"--screenshot-frame={frame}",
        f"--screenshot-warmup-frames={warmup}",
        f"--screenshot-settle-frames={settle}",
        "--screenshot-target=viewport", f"--screenshot={output}",
        "--max-lifetime-seconds=300", f"--log-level={log_level}",
    ]
    env = os.environ.copy()
    sdk = sdk_library_dir(root)
    if sdk is not None:
        env["DYLD_LIBRARY_PATH"] = f"{sdk}:{env.get('DYLD_LIBRARY_PATH', '')}".rstrip(":")
    env.pop("YA_SHADERS_REQUIRE_PREBUILT", None)
    log_path = out / f"{label}.log"
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log,
                                   stderr=subprocess.STDOUT, start_new_session=os.name != "nt")
        try:
            code = process.wait(timeout=300)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(process.pid)], check=False)
            else:
                os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=10)
            raise RuntimeError(f"{label} timed out; see {log_path}")
    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    # Only renderer-level complaints fail a capture. The scene already logs
    # background noise of its own (a missing component on a pinned entity, for
    # one), and a comparison harness that trips over those measures the scene
    # rather than the effect.
    # "[TAA]" on its own is the effect reporting an *intended* invalidation; only
    # its refusal paths count as failures.
    # allow_vuid_containing is for a probe that runs against a pipeline carrying a
    # known, unrelated validation message (the Forward layout's sampler-count VUID):
    # it must name the exact VUID, and every other VUID still fails the capture.
    failures = [line for line in body.splitlines()
                if any(marker in line for marker in
                       ("VUID-", "Validation Error", "Failed to load module",
                        "vkQueueSubmit", "mip generation failed", "resolve pass could not",
                        "[TAA] no resource factory", "[TAA] failed", "[TAA] cannot"))
                and not any(allowed in line for allowed in allow_vuid_containing)]
    background = [line for line in body.splitlines()
                  if any(marker in line for marker in ("[Error]", "[ERROR]"))]
    if code != 0 or not output.is_file() or failures:
        raise RuntimeError(f"{label} exit={code} shot={output.is_file()} failures={failures[:4]};"
                           f" see {log_path}")

    tick_match = re.search(r"Automation requested screenshot at frame (\d+)", body)
    invalidation = re.findall(r"\[TAA\] view \d+ history dropped: (.+)", body)
    with Image.open(output) as image:
        pixels = np.asarray(image.convert("RGBA")).copy()
    # A flat frame is usually a broken capture, but "nothing was drawn" is itself
    # the assertion in a culling probe (single-sided inside-cube = clear colour).
    if not allow_flat and pixels[:, :, :3].std() < 1:
        raise RuntimeError(f"{label}: blank capture")
    return pixels, {
        "command": command,
        "background_findings": background[:8],
        "capture_tick": int(tick_match.group(1)) if tick_match else None,
        "taa_invalidations": invalidation,
        "md5_pixels": hashlib.md5(pixels.tobytes()).hexdigest(),
        "md5_file": hashlib.md5(output.read_bytes()).hexdigest(),
        "png": str(output),
    }


def luma(pixels):
    return pixels[:, :, :3].astype(np.float32) @ np.array([0.299, 0.587, 0.114], dtype=np.float32)


def gradient(pixels):
    values = luma(pixels)
    gx = np.zeros_like(values)
    gy = np.zeros_like(values)
    gx[:, 1:-1] = 0.5 * (values[:, 2:] - values[:, :-2])
    gy[1:-1, :] = 0.5 * (values[2:, :] - values[:-2, :])
    return np.hypot(gx, gy)


def laplacian(values):
    return np.abs(4.0 * values[1:-1, 1:-1]
                  - values[:-2, 1:-1] - values[2:, 1:-1]
                  - values[1:-1, :-2] - values[1:-1, 2:])


def compare(reference, candidate):
    """What the switch did, in the terms the acceptance criteria name.

    The edge mask is where the reference has an edge: aliasing lives there, and
    it is the only place where "less energy" is a quality claim instead of a blur.
    """
    difference = np.abs(reference[:, :, :3].astype(np.int16) - candidate[:, :, :3].astype(np.int16))
    changed = difference.max(axis=2) > DIFF_THRESHOLD
    reference_gradient = gradient(reference)
    edge_mask = reference_gradient >= np.percentile(reference_gradient, 95.0)

    reference_laplacian = laplacian(luma(reference))
    candidate_laplacian = laplacian(luma(candidate))
    inner = edge_mask[1:-1, 1:-1]

    def masked_mean(values, mask):
        return float(values[mask].mean()) if mask.any() else 0.0

    reference_top = float(np.percentile(reference_gradient, 99.0))
    candidate_top = float(np.percentile(gradient(candidate), 99.0))
    ratio = masked_mean(candidate_laplacian, inner) / max(masked_mean(reference_laplacian, inner), 1e-6)
    return {
        "changed_pixels": int(changed.sum()),
        "changed_ratio": float(changed.mean()),
        "mean_abs_difference": float(difference.mean()),
        "edge_laplacian_reference": masked_mean(reference_laplacian, inner),
        "edge_laplacian_candidate": masked_mean(candidate_laplacian, inner),
        "edge_laplacian_ratio": ratio,
        "sharpness_reference_p99": reference_top,
        "sharpness_candidate_p99": candidate_top,
        "sharpness_ratio": candidate_top / max(reference_top, 1e-6),
        "edge_pixel_count": int(edge_mask.sum()),
    }


def psnr(reference, candidate):
    a = reference[:, :, :3].astype(np.float32)
    b = candidate[:, :, :3].astype(np.float32)
    mse = float(((a - b) ** 2).mean())
    return float("inf") if mse <= 0.0 else float(10.0 * np.log10((255.0 ** 2) / mse))


def side_by_side(out, left, right, left_label, right_label):
    height, width = left.shape[0], left.shape[1]
    canvas = Image.new("RGB", (width * 2, height + 28), (16, 16, 16))
    canvas.paste(Image.fromarray(left[:, :, :3]).convert("RGB"), (0, 28))
    canvas.paste(Image.fromarray(right[:, :, :3]).convert("RGB"), (width, 28))
    draw = ImageDraw.Draw(canvas)
    draw.text((12, 8), left_label, fill="white")
    draw.text((width + 12, 8), right_label, fill="white")
    path = out / f"{left_label}-vs-{right_label}.png".replace(" ", "-")
    canvas.save(path)
    return path


def run(args, root, out):
    source_scene = root / (args.scene or "Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json")
    scene = fixed_scene(root, source_scene, out, camera_position=(0.0, 2.0, 8.0))
    report = {
        "backend": args.backend,
        "mode": args.mode,
        "project": args.project,
        "source_scene": str(source_scene.relative_to(root)),
        "resolution": {"width": args.width, "height": args.height},
        "warmup": DEFAULT_WARMUP,
        "settle": DEFAULT_SETTLE,
        "captures": {},
        "sections": {},
    }
    frames = {}

    def shoot(label, **kwargs):
        pixels, info = capture(root, out, label, args,
                               scene=kwargs.pop("scene", scene),
                               width=kwargs.pop("width", args.width),
                               height=kwargs.pop("height", args.height), **kwargs)
        frames[label] = pixels
        report["captures"][label] = info
        return pixels

    runtime_config = root / RUNTIME_CONFIG
    saved_config = runtime_config.read_text(encoding="utf-8") if runtime_config.is_file() else None
    try:
        if args.only in ("all", "determinism", "aa", "convergence"):
            for state, taa in (("off", False), ("on", True)):
                for index in (1, 2):
                    shoot(f"{state}-{index}", taa=taa)
            report["sections"]["determinism"] = {
                state: {
                    "md5_pixels": [report["captures"][f"{state}-{i}"]["md5_pixels"] for i in (1, 2)],
                    "md5_file": [report["captures"][f"{state}-{i}"]["md5_file"] for i in (1, 2)],
                    "capture_tick": [report["captures"][f"{state}-{i}"]["capture_tick"] for i in (1, 2)],
                    "identical": (report["captures"][f"{state}-1"]["md5_pixels"] ==
                                  report["captures"][f"{state}-2"]["md5_pixels"]),
                }
                for state in ("off", "on")
            }

        if args.only in ("all", "aa", "convergence"):
            report["sections"]["aa"] = compare(frames["off-1"], frames["on-1"])
            report["sections"]["aa"]["side_by_side"] = str(
                side_by_side(out, frames["off-1"], frames["on-1"], "taa off", "taa on"))

        if args.only in ("all", "convergence"):
            # The converged image is the jittered average with more samples behind
            # it. Two warmups say whether the accumulation is still moving; the
            # supersampled reference says which of the two is closer to the truth.
            shoot("on-early", taa=True, warmup=EARLY_WARMUP)
            # Convergence without a reference image: in a static camera the
            # resolved image is an average that stops moving. The frame-to-frame
            # change is therefore the measurement -- it has to shrink as the
            # history grows, and it is taken two frames apart so each capture is
            # a separate run with its own history length.
            shoot("on-early-next", taa=True, warmup=EARLY_WARMUP + 2)
            shoot("on-late-next", taa=True, warmup=DEFAULT_WARMUP + 2)
            def mean_abs_difference(left, right):
                return float(np.abs(left[:, :, :3].astype(np.float32) -
                                    right[:, :, :3].astype(np.float32)).mean())

            report["sections"]["convergence"] = {
                # How far the 40-frame image still is from the 460-frame one.
                "psnr_early_vs_late": psnr(frames["on-early"], frames["on-1"]),
                "mean_abs_early_vs_late": mean_abs_difference(frames["on-early"], frames["on-1"]),
                # The floor: two settled captures whose tick (and therefore whose
                # jitter phase) differs. This is how much the resolved image moves
                # once no more history helps, so "early is as close as this" is
                # what "converged" has to mean for an effect that keeps sampling.
                "jitter_phase_floor": {
                    "mean_abs": mean_abs_difference(frames["on-late-next"], frames["on-1"]),
                    "ticks": [report["captures"]["on-1"]["capture_tick"],
                              report["captures"]["on-late-next"]["capture_tick"]],
                },
            }
            try:
                supersample_width = min(int(args.width * 1.5), 720)
                supersample_height = min(int(args.height * 1.5), 480)
                shoot("ssaa-reference", taa=False, width=supersample_width, height=supersample_height)
                reference = np.asarray(
                    Image.fromarray(frames["ssaa-reference"][:, :, :3]).resize(
                        (args.width, args.height), Image.BOX)).copy()
                for label in ("off-1", "on-1", "on-early"):
                    report["sections"]["convergence"][f"psnr_{label}_vs_ssaa"] = psnr(reference, frames[label])
                Image.fromarray(reference).save(out / "ssaa-reference-480x320.png")

                # Is the supersampled render even the same picture? A reference is
                # a quality bar only if the renderer is resolution invariant apart
                # from sampling. Measure that instead of assuming it: 8x8 block
                # averages remove aliasing, so what is left is content that changed
                # with the resolution (and that makes the reference a different
                # image, not a better one).
                def block_means(pixels, block=8):
                    height = pixels.shape[0] // block * block
                    width = pixels.shape[1] // block * block
                    values = pixels[:height, :width, :3].astype(np.float32)
                    return values.reshape(height // block, block, width // block, block, 3).mean(axis=(1, 3))

                low_frequency = float(np.abs(block_means(reference) - block_means(frames["off-1"])).mean())
                report["sections"]["convergence"]["ssaa_reference"] = {
                    "width": supersample_width,
                    "height": supersample_height,
                    "filter": "BOX",
                    "low_frequency_gap": low_frequency,
                    "usable": low_frequency < 2.0,
                    "note": "a low-frequency gap above ~2/255 means the higher resolution rendered "
                            "a different picture, so its PSNR is not a quality bar",
                }
            except RuntimeError as error:
                # A reference is nice to have, not a precondition: the acceptance
                # criteria allow the off baseline to stand in, and the reason is
                # recorded rather than the section being silently dropped.
                report["sections"]["convergence"]["ssaa_reference_error"] = str(error)

        if args.only in ("all", "invalidation"):
            # A render-resolution change resizes the View. The frames right after
            # it are the ones that would carry a stale framing if history survived.
            resize = {"frame": 60, "width": args.width - 80, "height": args.height - 20}
            # Short warmup on purpose: the capture has to land a couple of frames
            # after the resize, not at the end of a 460-frame settle (which would
            # show two identical settled frames and prove nothing).
            shoot("resize-next", taa=True, frame=resize["frame"] + 2,
                  warmup=5, settle=2, resolution_switch=resize)
            shoot("resize-settled", taa=True, frame=resize["frame"] + 40,
                  warmup=5, settle=2, resolution_switch=resize)
            report["sections"]["invalidation"] = {
                "resize": {
                    "switch": resize,
                    "next_frame_vs_settled": compare(frames["resize-settled"], frames["resize-next"]),
                    "md5_next": report["captures"]["resize-next"]["md5_pixels"],
                    "md5_settled": report["captures"]["resize-settled"]["md5_pixels"],
                    "invalidations_next": report["captures"]["resize-next"]["taa_invalidations"],
                    "invalidations_settled": report["captures"]["resize-settled"]["taa_invalidations"],
                    "side_by_side": str(side_by_side(
                        out, frames["resize-next"], frames["resize-settled"],
                        "resize +2", "resize +40")),
                },
            }
        if args.only in ("all", "invalidation", "teleport"):
            # A camera cut. This is the case the per-pixel rules have to carry:
            # the jump is under the wholesale-invalidation threshold on purpose,
            # so the evidence is "nothing smeared" rather than "the history was
            # thrown away". The frames right after the move are the ones a ghost
            # would be visible in; comparing them with the settled frame is the
            # same test without needing a second reference image.
            teleport_update = 60
            teleport_scene = fixed_scene(
                root, source_scene, out, camera_position=(0.0, 2.0, 8.0),
                name="teleport.scene.json",
                teleport_script=write_teleport_script(
                    out, teleport_update, args.teleport_position))
            shoot("teleport-next", taa=True, frame=teleport_update + 3,
                  warmup=5, settle=2, scene=teleport_scene)
            shoot("teleport-settled", taa=True, frame=teleport_update + 40,
                  warmup=5, settle=2, scene=teleport_scene)
            report["sections"].setdefault("invalidation", {})["teleport"] = {
                "update": teleport_update,
                "position": list(args.teleport_position),
                "next_vs_settled": compare(frames["teleport-settled"], frames["teleport-next"]),
                "invalidations_next": report["captures"]["teleport-next"]["taa_invalidations"],
                "side_by_side": str(side_by_side(
                    out, frames["teleport-next"], frames["teleport-settled"],
                    "teleport +3", "teleport +40")),
            }
    finally:
        # Hand the runtime document back without the probe key: the app persists
        # the settings it ran with, so a capture must not leave TAA switched on
        # for the next one.
        if runtime_config.is_file():
            try:
                document = json.loads(runtime_config.read_text(encoding="utf-8"))
            except json.JSONDecodeError:
                document = {}
            remove_key(document, TAA_KEY_PATH)
            write_json(runtime_config, document)
        elif saved_config is not None:
            write_json(runtime_config, json.loads(saved_config))

    write_json(out / "taa-report.json", report)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--mode", default="release", choices=["debug", "releasedbg", "release"])
    parser.add_argument("--backend", default="vulkan")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--scene", default=None,
                        help="scene json; without it the HelloMaterial scene is parked at (0,2,8)")
    parser.add_argument("--width", type=int, default=480)
    parser.add_argument("--height", type=int, default=320)
    parser.add_argument("--teleport-position", type=float, nargs=3, default=[0.0, 2.0, 20.0],
                        help="where the camera script moves the camera; a jump under the "
                             "wholesale threshold exercises the per-pixel rules")
    parser.add_argument("--only", default="all",
                        choices=["all", "determinism", "aa", "convergence", "invalidation", "teleport"])
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not runtime_binary(root, args.mode).is_file():
        raise SystemExit(f"no ya-runtime for mode {args.mode}: build it first")
    os.environ["YA_RHI"] = args.backend
    report = run(args, root, out)
    print(json.dumps(report["sections"], indent=2))


if __name__ == "__main__":
    main()
