#!/usr/bin/env python3
"""Directional-shadow bias margin probe (R-05 precondition; no production code).

Answers one question with pixels instead of adjectives: **how much of the current
depth bias is margin, and how much is load-bearing?** PCSS multiplies whatever
slack it is handed into a penumbra radius, so measuring this first is the whole
point of the task -- a soft shadow built on an unmeasured bias just makes the
wrong slack look blurrier.

What it measures, per (scene, pose, bias):

    acne      pixels that go dark ONLY because the bias got smaller, far from any
              shadow the conservative setting already produced. This bounds how
              low bias can go. Swept over both magnitude thresholds: a 1-of-9 PCF
              tap showing occlusion darkens a pixel far less than a real shadow.
    growth    pixels that go dark NEXT TO the known shadow. That is the shadow
              walking back toward its caster as the slack shrinks (the useful
              side of lower bias), not an artifact.
    darkness  mean luminance inside the known shadow vs the same pixels with the
              directional light shadows off.
    edge      the 10-90 % luminance transition width in pixels across the shadow
              boundary, plus the 95th-percentile gradient. This is the number a
              PCSS penumbra has to be compared against.

Cascade isolation is by construction, not by per-pixel math: with the Medium
preset the first split sits at 50.09 world units of view depth (measured; see the
evidence doc), so a 40x40 ground seen from 5 units up is cascade 0 only, while a
240x240 ground seen from 150 units up is cascade 1 only.

Run with an interpreter that has numpy + Pillow (the bundled runtime python):

    /Users/mark/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/python/bin/python3 \
        Engine/Test/Integration/render/bias_margin_probe.py --out Engine/Saved/bias-margin

Nothing here writes into the repository: scenes, configs, shots and logs are all
generated under --out.
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

WORKSPACE = Path(__file__).resolve().parents[4]
PROJECT = "HelloMaterial"
REFERENCE_SCENE = "Example/HelloMaterial/Content/Scenes/ShadowStability.scene.json"

# The preset under test: Medium == what ships by default (2 cascades, 1024, PCF_Low).
# The bias values are shadow TEXEL counts (the unit changed together with the key names, see
# ShadowSettings.h) and the two numbers here are the contract's defaults, so "no override"
# and "override with the default" capture the same image.
BASE_SHADOW = {
    "quality": "medium",
    "resolution": 1024,
    "directionalEnabled": True,
    "directionalCascades": 2,
    "directionalCascadesEnabled": True,
    "pointLightEnabled": False,
    "biasTexels": 0.05,
    "normalBiasTexels": 1.5,
}
DEFAULT_BIASES = [1.68, 0.05, 0.02]

CAPTURE_FRAME = 40


def load_reference_entities():
    with open(WORKSPACE / REFERENCE_SCENE, encoding="utf-8") as handle:
        return json.load(handle)["entities"]


def next_entity_id(entities):
    taken = [e.get("id", 0) for e in entities]
    return max(taken + [99]) + 1


def clone_entity(entities, name, new_name, position, scale):
    """Clone an existing entity and retarget its transform.

    Cloning rather than hand-writing the JSON: the scene schema is the engine's,
    and a hand-written entity that misses a required component fails *silently*
    (the whole scene refuses to load). Every clone also keeps an explicit id,
    which the loader needs to keep entities apart.
    """
    source = next(e for e in entities if e["name"] == name)
    entity = json.loads(json.dumps(source))
    entity["name"] = new_name
    entity["id"] = next_entity_id(entities)
    entity["components"]["TransformComponent"]["_position"] = list(position)
    entity["components"]["TransformComponent"]["_scale"] = list(scale)
    return entity


def scene_for_pose(entities, name, camera_position, camera_rotation):
    scene = {"name": name, "version": 1.0, "entities": json.loads(json.dumps(entities))}
    camera = next(e for e in scene["entities"] if e["name"] == "Camera")
    camera["components"]["TransformComponent"]["_position"] = list(camera_position)
    camera["components"]["TransformComponent"]["_rotation"] = list(camera_rotation)
    return scene


def engine_env(runtime_bin=None):
    """The loader variables the runtime needs, set here instead of by the caller.

    A capture script that depends on the caller having exported DYLD_LIBRARY_PATH
    fails with "Library not loaded: @rpath/libvulkan.1.dylib" and looks like an
    engine bug; resolving it once, in the script, is what makes it re-runnable.
    """
    env = dict(os.environ)
    lib_dirs = []
    if runtime_bin:
        lib_dirs.append(str(Path(runtime_bin).resolve().parent))
    lib_dirs.append(str(WORKSPACE / "build" / "macosx" / "arm64" / "release"))
    sdk_libs = sorted((WORKSPACE / "Engine/ThirdParty/VulkanSDK").glob("*/macOS/lib"))
    if sdk_libs:
        lib_dirs.append(str(sdk_libs[-1]))
    inherited = env.get("DYLD_LIBRARY_PATH")
    if inherited:
        lib_dirs.append(inherited)
    env["DYLD_LIBRARY_PATH"] = ":".join(lib_dirs)
    icds = sorted((WORKSPACE / "Engine/ThirdParty/VulkanSDK").glob("*/macOS/share/vulkan/icd.d/MoltenVK_icd.json"))
    if icds and "VK_ICD_FILENAMES" not in env:
        env["VK_ICD_FILENAMES"] = str(icds[-1])
    return env


def build_scenes(out_dir):
    """Four probes: the shipped scene at two poses, plus one isolation per cascade."""
    entities = load_reference_entities()
    scenes = {}

    # 1. The shipped scene unchanged: the pose the baseline used, plus a grazing
    #    pose where a flat surface has the most depth slope per texel.
    scenes["stab_contact"] = scene_for_pose(entities, "bias stab contact", [0.0, 6.0, 14.0], [-18.0, 0.0, 0.0])
    scenes["stab_graze"] = scene_for_pose(entities, "bias stab graze", [0.0, 1.6, 18.0], [-4.0, 0.0, 0.0])

    # 2. Cascade 0 only: 40x40 ground, camera 5 units up, everything inside the
    #    50.09 first split. The caster rests on the ground so the contact edge is
    #    in frame; the pillar throws a long edge to measure transition width on.
    small = scene_for_pose(entities, "bias near", [0.0, 5.0, 14.0], [-20.0, 0.0, 0.0])
    small["entities"] = [e for e in small["entities"] if e["name"] != "Caster"]
    small["entities"].append(clone_entity(small["entities"], "Ground", "CasterNear", [0.0, 1.05, 0.0], [2.0, 2.0, 2.0]))
    small["entities"].append(clone_entity(small["entities"], "Ground", "PillarNear", [4.0, 4.05, 0.0], [1.0, 8.0, 1.0]))
    small["entities"].append(clone_entity(small["entities"], "Ground", "WallNear", [-6.0, 2.05, -6.0], [8.0, 4.0, 0.4]))
    scenes["near_c0"] = small

    # 3. Cascade 1 only: 240x240 ground seen from 150 units up, so every visible
    #    fragment is past the first split and is sampled from the coarse cascade.
    far_entities = json.loads(json.dumps(entities))
    ground = next(e for e in far_entities if e["name"] == "Ground")
    ground["components"]["TransformComponent"]["_scale"] = [240.0, 0.2, 240.0]
    caster = next(e for e in far_entities if e["name"] == "Caster")
    caster["components"]["TransformComponent"]["_position"] = [0.0, 1.05, 0.0]
    caster["components"]["TransformComponent"]["_scale"] = [2.0, 2.0, 2.0]
    scenes["far_c1"] = scene_for_pose(far_entities, "bias far", [0.0, 150.0, 0.0], [-80.0, 0.0, 0.0])

    paths = {}
    scene_dir = out_dir / "scenes"
    scene_dir.mkdir(parents=True, exist_ok=True)
    for name, scene in scenes.items():
        path = scene_dir / (name + ".scene.json")
        with open(path, "w", encoding="utf-8") as handle:
            json.dump(scene, handle, indent=1)
            handle.write("\n")
        paths[name] = path
    return paths


def write_config(out_dir, tag, shadow, frame):
    config = {"shadow": shadow, "screenshot": {"target": "viewport", "frame": frame}}
    path = out_dir / "configs" / (tag + ".json")
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(config, handle, indent=2)
        handle.write("\n")
    return path


def engine_command(scene, config, output, frame, runtime_bin, log_level="warn"):
    """One capture run.

    `ya run` is the documented entry point, but it rebuilds first: on a shared
    checkout another line's half-finished edit makes that rebuild fail, and a
    measurement must not be blocked by someone else's working tree. --runtime-bin
    runs the last good binary against the current dylibs instead.
    """
    engine_args = [
        "--scene=" + str(scene),
        "--automation-config=" + str(config),
        "--exit-after-frame=" + str(frame + 90),
        "--screenshot=" + str(output),
        "--screenshot-frame=" + str(frame),
        # warn by default (a measurement log should be quiet), but a probe that has to prove a
        # switch happened needs the INFO line that reports it.
        "--log-level=" + log_level,
    ]
    if runtime_bin:
        project = WORKSPACE / "Example" / PROJECT / (PROJECT + ".yaproject")
        return [str(runtime_bin), "--ya-project=" + str(project)] + engine_args
    return [str(WORKSPACE / "ya"), "run", PROJECT, "--"] + engine_args


def run_capture(scene, config, output, log_path, frame, runtime_bin=None, retry_seconds=900.0,
                log_level="warn"):
    """Run one capture, waiting out another instance of the same project.

    The engine refuses to start twice against one project, and this checkout is
    shared with other agents who run their own captures. Waiting is the correct
    behaviour here: killing their instance would delete their measurement.
    """
    import time

    deadline = time.monotonic() + retry_seconds
    while True:
        command = engine_command(scene, config, output, frame, runtime_bin, log_level)
        with open(log_path, "w", encoding="utf-8") as handle:
            result = subprocess.run(command, cwd=WORKSPACE, stdout=handle, stderr=subprocess.STDOUT,
                                    env=engine_env(runtime_bin))
        body = Path(log_path).read_text(encoding="utf-8", errors="replace")
        if result.returncode == 0 and os.path.exists(output):
            return
        if "already running as pid" in body and time.monotonic() < deadline:
            time.sleep(5.0)
            continue
        if result.returncode != 0:
            raise SystemExit("runtime exited %d; see %s" % (result.returncode, log_path))
        raise SystemExit("no screenshot at %s; see %s" % (output, log_path))


def luminance(path):
    rgb = np.asarray(Image.open(path).convert("RGB"), dtype=np.float64)
    return 0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]


def dilate(mask, radius):
    """Square dilation; a box kernel separates "next to the shadow" from "far"."""
    out = mask.copy()
    for shift in range(1, radius + 1):
        out[shift:, :] |= mask[:-shift, :]
        out[:-shift, :] |= mask[shift:, :]
        out[:, shift:] |= out[:, :-shift]
        out[:, :-shift] |= out[:, shift:]
    return out


def edge_numbers(on, off, mask):
    """Transition width and peak gradient across the known shadow boundary."""
    inner = mask & ~dilate(~mask, 1)
    band = dilate(mask, 2) & ~mask
    if not band.any() or not inner.any():
        return {"edge_width_px": None, "peak_gradient": None, "shadow_mean": None, "lit_reference": None}
    gy, gx = np.gradient(off)
    gradient = np.hypot(gx, gy)[band]
    outside_level = float(np.median(off[band]))
    inside_level = float(np.median(on[inner]))
    span = abs(outside_level - inside_level)
    peak = float(np.percentile(gradient, 95)) if gradient.size else 0.0
    width = (0.8 * span / peak) if peak > 1e-6 else None
    return {
        "edge_width_px": round(float(width), 3) if width is not None else None,
        "peak_gradient": round(peak, 3),
        "shadow_mean": round(inside_level, 3),
        "lit_reference": round(outside_level, 3),
    }


def open_ground(off, dark_baseline, margin):
    """Surfaces with nothing to shadow them: no silhouette edge, no shadow nearby.

    Acne has to be measured here and nowhere else. Near a caster the shadow
    legitimately *grows* when the slack shrinks -- that growth is the contact
    gap closing, which is the point of lowering the bias, not an artifact. Only
    the open surface far from every geometric edge can turn dark for no reason.
    """
    gy, gx = np.gradient(off)
    silhouette = np.hypot(gx, gy) > 3.0
    busy = dilate(silhouette, margin) | dilate(dark_baseline, margin)
    return (~busy) & (off > 20) & (off < 250)


def analyze(off_path, baseline_path, test_path, thresholds):
    off = luminance(off_path)
    baseline_on = luminance(baseline_path)
    on = luminance(test_path)

    dark_baseline = (off - baseline_on) > thresholds["shadow"]
    dark_test = (off - on) > thresholds["shadow"]
    delta = off - on

    open_region = open_ground(off, dark_baseline, thresholds["open_margin_px"])
    open_px = max(int(open_region.sum()), 1)
    if open_region.sum() < 0.05 * off.size:
        print("warning: open ground collapsed to %d px -- the reference capture is itself "
              "shadowed, so the acne columns below mean nothing (pass a known-clean bias first)"
              % int(open_region.sum()), file=sys.stderr)
    acne_open = (delta > thresholds["shadow"]) & open_region
    acne_open_faint = (delta > thresholds["faint"]) & open_region
    open_delta = delta[open_region]

    near_baseline = dilate(dark_baseline, thresholds["adjacent_px"])
    growth = dark_test & near_baseline & ~dark_baseline

    result = {
        "open_px": int(open_region.sum()),
        "shadow_px": int(dark_test.sum()),
        "baseline_shadow_px": int(dark_baseline.sum()),
        # Shadow the conservative setting was suppressing: the contact gap closing.
        "growth_px": int(growth.sum()),
        "shadow_area_ratio": round(float(dark_test.sum()) / max(int(dark_baseline.sum()), 1), 5),
        "acne_open_px": int(acne_open.sum()),
        "acne_open_permille": round(1000.0 * float(acne_open.sum()) / open_px, 4),
        "acne_open_faint_px": int(acne_open_faint.sum()),
        "acne_open_faint_permille": round(1000.0 * float(acne_open_faint.sum()) / open_px, 4),
        "open_delta_mean": round(float(np.mean(open_delta)) if open_delta.size else 0.0, 4),
        "open_delta_p999": round(float(np.percentile(open_delta, 99.9)) if open_delta.size else 0.0, 4),
        "open_delta_max": round(float(np.max(open_delta)) if open_delta.size else 0.0, 4),
    }
    result.update(edge_numbers(on, off, dark_baseline))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", default=str(WORKSPACE / "Engine/Saved/bias-margin"))
    parser.add_argument("--biases", default=",".join(str(b) for b in DEFAULT_BIASES))
    parser.add_argument("--scenes", default="stab_contact,stab_graze,near_c0,far_c1")
    parser.add_argument("--big-resolution", type=int, default=0,
                        help="also capture every scene at this shadow resolution (texel scaling test)")
    parser.add_argument("--shadow-threshold", type=float, default=12.0)
    parser.add_argument("--faint-threshold", type=float, default=4.0)
    parser.add_argument("--adjacent-px", type=int, default=12)
    parser.add_argument("--open-margin-px", type=int, default=24)
    parser.add_argument("--normal-bias", type=float, default=BASE_SHADOW["normalBiasTexels"],
                        help="normalBias for every capture (0 isolates the depth slack alone)")
    parser.add_argument("--runtime-bin", default=None,
                        help="run this prebuilt ya-runtime instead of 'ya run' (skips the rebuild)")
    parser.add_argument("--retry-seconds", type=float, default=900.0)
    args = parser.parse_args()

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    shots = out_dir / "shots"
    logs = out_dir / "logs"
    shots.mkdir(exist_ok=True)
    logs.mkdir(exist_ok=True)

    biases = [float(b) for b in args.biases.split(",") if b.strip()]
    scene_filter = [s.strip() for s in args.scenes.split(",") if s.strip()]
    thresholds = {"shadow": args.shadow_threshold, "faint": args.faint_threshold,
                  "adjacent_px": args.adjacent_px, "open_margin_px": args.open_margin_px}
    BASE_SHADOW["normalBiasTexels"] = args.normal_bias
    scene_paths = build_scenes(out_dir)

    resolutions = [BASE_SHADOW["resolution"]]
    if args.big_resolution:
        resolutions.append(args.big_resolution)

    rows = []
    done = 0
    # The acne region and the "known shadow" mask are both keyed off the FIRST bias in
    # --biases, so that entry is the reference and must be a configuration known to be
    # clean. Feeding a single broken bias makes the mask itself spurious and every open
    # pixel disappears; the warning below is what catches that mistake.
    total = len(scene_filter) * (len(biases) * len(resolutions) + len(resolutions))

    for scene_name in scene_filter:
        scene = scene_paths[scene_name]
        for resolution in resolutions:
            off_tag = "%s.r%d.off" % (scene_name, resolution)
            off_png = shots / (off_tag + ".png")
            if not os.path.exists(off_png):
                shadow = dict(BASE_SHADOW, resolution=resolution, directionalEnabled=False)
                config = write_config(out_dir, off_tag, shadow, CAPTURE_FRAME)
                run_capture(scene, config, str(off_png), logs / (off_tag + ".log"), CAPTURE_FRAME,
                            args.runtime_bin, args.retry_seconds)
            done += 1
            print("[%d/%d] %s" % (done, total, off_tag), flush=True)

            baseline_png = None
            for bias in biases:
                tag = "%s.r%d.b%g" % (scene_name, resolution, bias)
                png = shots / (tag + ".png")
                if not os.path.exists(png):
                    shadow = dict(BASE_SHADOW, resolution=resolution, biasTexels=bias)
                    config = write_config(out_dir, tag, shadow, CAPTURE_FRAME)
                    run_capture(scene, config, str(png), logs / (tag + ".log"), CAPTURE_FRAME,
                                args.runtime_bin, args.retry_seconds)
                if bias == biases[0]:
                    baseline_png = png
                done += 1
                print("[%d/%d] %s" % (done, total, tag), flush=True)

            for bias in biases:
                png = shots / ("%s.r%d.b%g.png" % (scene_name, resolution, bias))
                metrics = analyze(off_png, baseline_png, png, thresholds)
                rows.append({"scene": scene_name, "resolution": resolution, "bias": bias,
                             "screenshot": str(png), "off_screenshot": str(off_png),
                             "baseline_bias": biases[0], **metrics})

    payload = {"base_shadow": BASE_SHADOW, "biases": biases, "thresholds": thresholds,
               "capture_frame": CAPTURE_FRAME, "rows": rows}
    with open(out_dir / "bias_margin.json", "w", encoding="utf-8") as handle:
        json.dump(payload, handle, indent=2)
        handle.write("\n")

    header = ("scene         res   bias  shadow_px  area_x  growth  open_px  acne_open  acne_faint"
              "  openDmean  openDmax   dark  edge_px  peak_grad")
    print("\n" + header)
    print("-" * len(header))
    def num(value):
        """None -> nan: a pose with no shadow in frame has no edge to measure."""
        return float("nan") if value is None else value

    for row in rows:
        dark = num(row["shadow_mean"])
        edge = num(row["edge_width_px"])
        print("%-13s %5d %7g %10d %7.3f %7d %8d %10d %11d %9.3f %8.2f %6.1f %8.2f %10.2f" % (
            row["scene"], row["resolution"], row["bias"], row["shadow_px"], row["shadow_area_ratio"],
            row["growth_px"], row["open_px"], row["acne_open_px"], row["acne_open_faint_px"],
            row["open_delta_mean"], row["open_delta_max"], dark, edge, row["peak_gradient"]))
    print("\nwrote %s" % (out_dir / "bias_margin.json"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
