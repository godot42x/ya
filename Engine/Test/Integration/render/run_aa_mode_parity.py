#!/usr/bin/env python3
"""One anti-aliasing mode: capture off/fxaa/taa and check what the mode changed.

`render.antialiasing` (and its automation twin `smoke.antialiasing`) replaced two
independent switches -- FXAA on the postprocessing state, TAA on the deferred
settings -- which could both be on. This script is the evidence for that change:

  determinism  off / fxaa / taa, two captures each, md5 identical per mode
  modes        pairwise pixel diffs: the three modes are three different images
  mutual       a mode never runs the other's stage (log: [TAA] lines only for taa)
  legacy       both old switches on, no mode key -> the taa image + one WARN
  forward      Forward + taa -> a resolved image: differs from Forward + off,
               runs the [TAA] stage, and prints no refusal
  compat       smoke.deferred.taa.enabled still produces the taa image

Capture plumbing (fixed scene, 480x320, warmup, log filtering) is the TAA
harness's; this script only varies the mode.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_taa_parity as taa  # noqa: E402  (same directory, one capture implementation)

MODES = ("off", "fxaa", "taa")
AA_WARN_MARKERS = {
    "legacy_conflict": "both render.postprocess.fxaa.enabled and render.deferred.taa.enabled",
    "unknown_value": "unknown render.antialiasing value",
}
# The line a strategy that runs no temporal resolve used to print. Forward runs
# one now, so the presence of this line is the regression this section watches for.
FORWARD_REFUSAL_MARKER = "has no TAA resolve yet"


def _node(document, keys):
    node = document
    for key in keys:
        node = node.setdefault(key, {})
    return node


def write_runtime_config(path, *, mode=None, legacy_fxaa=None, legacy_taa=None):
    """Lay out the runtime document for one case: the mode key, the two switches
    it replaced, or none of them."""
    document = {}
    render = document.setdefault("render", {})
    if mode is not None:
        render["antialiasing"] = mode
    if legacy_fxaa is not None:
        _node(document, ("render", "postprocess", "fxaa"))["enabled"] = legacy_fxaa
    if legacy_taa is not None:
        _node(document, ("render", "deferred", "taa"))["enabled"] = legacy_taa
    path.parent.mkdir(parents=True, exist_ok=True)
    taa.write_json(path, document)


def log_lines(root, out, label, marker):
    log = out / f"{label}.log"
    if not log.is_file():
        return []
    body = log.read_text(encoding="utf-8", errors="replace")
    return [line for line in body.splitlines() if marker in line]


def run(args, root, out):
    source_scene = root / (args.scene or "Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json")
    scene = taa.fixed_scene(root, source_scene, out, camera_position=(0.0, 2.0, 8.0))
    report = {
        "mode": args.mode,
        "resolution": {"width": args.width, "height": args.height},
        "warmup": taa.DEFAULT_WARMUP,
        "settle": taa.DEFAULT_SETTLE,
        "captures": {},
        "sections": {},
    }
    frames = {}

    def shoot(label, **kwargs):
        pixels, info = taa.capture(root, out, label, args,
                                   scene=kwargs.pop("scene", scene),
                                   width=kwargs.pop("width", args.width),
                                   height=kwargs.pop("height", args.height),
                                   **kwargs)
        frames[label] = pixels
        report["captures"][label] = info
        return pixels

    runtime_config = root / taa.RUNTIME_CONFIG
    saved_config = runtime_config.read_text(encoding="utf-8") if runtime_config.is_file() else None
    try:
        # --- the three modes, twice each -------------------------------------
        write_runtime_config(runtime_config)  # no AA keys: the automation override decides
        for mode in MODES:
            for index in (1, 2):
                shoot(f"{mode}-{index}", aa_mode=mode)
        report["sections"]["determinism"] = {
            mode: {
                "md5_pixels": [report["captures"][f"{mode}-{i}"]["md5_pixels"] for i in (1, 2)],
                "identical": (report["captures"][f"{mode}-1"]["md5_pixels"] ==
                              report["captures"][f"{mode}-2"]["md5_pixels"]),
            }
            for mode in MODES
        }

        # --- the modes are different images -----------------------------------
        pairs = (("off", "fxaa"), ("off", "taa"), ("fxaa", "taa"))
        report["sections"]["modes"] = {
            f"{left}_vs_{right}": {
                **taa.compare(frames[f"{left}-1"], frames[f"{right}-1"]),
                "side_by_side": str(taa.side_by_side(out, frames[f"{left}-1"], frames[f"{right}-1"],
                                                     left, right)),
            }
            for left, right in pairs
        }
        report["sections"]["modes"]["md5_unique"] = len({report["captures"][f"{m}-1"]["md5_pixels"]
                                                         for m in MODES}) == 3

        # --- mutual exclusion, read off the log ------------------------------
        taa_lines = {mode: len(log_lines(root, out, f"{mode}-1", "[TAA]")) for mode in MODES}
        report["sections"]["mutual_exclusion"] = {
            "taa_log_lines": taa_lines,
            # The TAA stage only runs (and so only allocates history) in taa mode.
            "taa_stage_only_in_taa_mode": (taa_lines["off"] == 0 and taa_lines["fxaa"] == 0 and
                                           taa_lines["taa"] > 0),
            # The FXAA pass only runs in fxaa mode, and it is visible: its image
            # differs from the off one in the same scene at the same tick.
            "fxaa_pass_ran_only_in_fxaa_mode": compare_or_none(frames, "off", "fxaa"),
        }

        # --- legacy: both switches on, no mode key ---------------------------
        write_runtime_config(runtime_config, legacy_fxaa=True, legacy_taa=True)
        shoot("legacy-both")
        report["sections"]["legacy"] = {
            "both_switches_on_matches_taa": (report["captures"]["legacy-both"]["md5_pixels"] ==
                                             report["captures"]["taa-1"]["md5_pixels"]),
            "warn_once": len(log_lines(root, out, "legacy-both", AA_WARN_MARKERS["legacy_conflict"])),
            "vs_taa": taa.compare(frames["taa-1"], frames["legacy-both"]),
            "vs_fxaa": taa.compare(frames["fxaa-1"], frames["legacy-both"]),
        }

        # --- legacy automation key still means taa ---------------------------
        write_runtime_config(runtime_config)
        shoot("compat-taa", taa=True)  # the pre-mode automation bool
        report["sections"]["compat"] = {
            "legacy_bool_matches_mode_capture": (report["captures"]["compat-taa"]["md5_pixels"] ==
                                                 report["captures"]["taa-1"]["md5_pixels"]),
            "vs_taa": taa.compare(frames["taa-1"], frames["compat-taa"]),
        }

        # --- Forward refuses taa, and the image says so -----------------------
        # The mode comes from the runtime config, not the automation override: that
        # is the shape a user actually hits ("I asked for taa, my pipeline is
        # Forward"), and it is the Forward pipeline's own init that has to refuse
        # it. Both sides are captured twice so "equal" cannot be a lucky run of a
        # strategy whose warmup floor is unmeasured.
        forward = {"renderPipeline": {"target": "forward", "frame": 1}}
        write_runtime_config(runtime_config, mode="off")
        shoot("forward-off-1", extra=forward)
        shoot("forward-off-2", extra=forward)
        write_runtime_config(runtime_config, mode="taa")
        shoot("forward-taa-1", extra=forward)
        shoot("forward-taa-2", extra=forward)
        # Forward runs its own TAA resolve now, so taa and off are supposed to
        # differ -- and Forward is still not bit-stable on this host even against
        # itself, so the noise floor is measured in the same run and the mode
        # difference is reported next to it.
        noise_floor = pixel_delta(frames["forward-off-1"], frames["forward-off-2"])
        taa_noise   = pixel_delta(frames["forward-taa-1"], frames["forward-taa-2"])
        taa_vs_off  = pixel_delta(frames["forward-off-1"], frames["forward-taa-1"])
        structural  = taa.compare(frames["forward-off-1"], frames["forward-taa-1"])
        report["sections"]["forward"] = {
            "md5": {label: report["captures"][label]["md5_pixels"]
                    for label in ("forward-off-1", "forward-off-2", "forward-taa-1", "forward-taa-2")},
            "off_self_noise": noise_floor,
            "taa_self_noise": taa_noise,
            "taa_vs_off": taa_vs_off,
            "off_deterministic": (report["captures"]["forward-off-1"]["md5_pixels"] ==
                                  report["captures"]["forward-off-2"]["md5_pixels"]),
            "taa_deterministic": (report["captures"]["forward-taa-1"]["md5_pixels"] ==
                                  report["captures"]["forward-taa-2"]["md5_pixels"]),
            "taa_equals_off": (report["captures"]["forward-taa-1"]["md5_pixels"] ==
                               report["captures"]["forward-off-1"]["md5_pixels"]),
            "refusals": [len(log_lines(root, out, label, FORWARD_REFUSAL_MARKER))
                         for label in ("forward-taa-1", "forward-taa-2")],
            "taa_log_lines": [len(log_lines(root, out, label, "[TAA]"))
                              for label in ("forward-taa-1", "forward-taa-2")],
            # A half-applied TAA (jitter without a resolve) moves every silhouette;
            # it does not leave four pixels on material surfaces. These two say so
            # in the terms the effect works in.
            "sharpness_ratio": structural["sharpness_ratio"],
            "edge_laplacian_ratio": structural["edge_laplacian_ratio"],
            "vs_off": structural,
        }
    finally:
        if saved_config is not None:
            runtime_config.write_text(saved_config, encoding="utf-8")
        elif runtime_config.is_file():
            runtime_config.unlink()

    write_json = getattr(taa, "write_json")
    write_json(out / "aa-mode-report.json", report)
    return report


def pixel_delta(left, right):
    """Raw pixel agreement, no quality claim: how many pixels moved and by how
    much. The Forward section needs this because that strategy is not bit-stable
    on this host even against itself, so an md5 comparison alone would report its
    own noise as a rendering difference."""
    difference = np.abs(left[:, :, :3].astype(np.int16) - right[:, :, :3].astype(np.int16))
    per_pixel = difference.max(axis=2)
    return {
        "changed_gt8": int((per_pixel > 8).sum()),
        "changed_gt0": int((per_pixel > 0).sum()),
        "max_abs": int(per_pixel.max()),
        "mean_abs": float(difference.mean()),
    }


def compare_or_none(frames, left, right):
    """Did the mode actually change the image, in numbers a reviewer can check."""
    result = taa.compare(frames[f"{left}-1"], frames[f"{right}-1"])
    return {
        "changed_pixels": result["changed_pixels"],
        "changed_ratio": result["changed_ratio"],
        "mean_abs_difference": result["mean_abs_difference"],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--mode", default="release", choices=["debug", "releasedbg", "release"])
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--scene", default=None)
    parser.add_argument("--width", type=int, default=480)
    parser.add_argument("--height", type=int, default=320)
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    report = run(args, root, out)
    identical = {mode: report["sections"]["determinism"][mode]["identical"] for mode in MODES}
    forward = report["sections"]["forward"]
    summary = {
        "identical": identical,
        "unique_images": report["sections"]["modes"]["md5_unique"],
        "taa_log_lines": report["sections"]["mutual_exclusion"]["taa_log_lines"],
        "legacy_both_matches_taa": report["sections"]["legacy"]["both_switches_on_matches_taa"],
        "legacy_warn_count": report["sections"]["legacy"]["warn_once"],
        "forward_off_deterministic": forward["off_deterministic"],
        "forward_taa_equals_off": forward["taa_equals_off"],
        "forward_taa_vs_off_changed_gt8": forward["taa_vs_off"]["changed_gt8"],
        "forward_off_self_noise": forward["off_self_noise"],
        "forward_taa_vs_off": forward["taa_vs_off"],
        "forward_sharpness_ratio": round(forward["sharpness_ratio"], 5),
        "forward_warn_counts": forward["refusals"],
        "forward_taa_log_lines": forward["taa_log_lines"],
        "compat_bool_matches": report["sections"]["compat"]["legacy_bool_matches_mode_capture"],
    }
    print(json.dumps(summary, indent=2))
    # Forward + taa is a *resolved* image now, so the criteria invert: it must
    # differ from Forward + off by real pixels, the [TAA] stage must appear in the
    # log, and the old "no TAA resolve yet" refusal must never be printed again.
    ok = (all(identical.values()) and report["sections"]["modes"]["md5_unique"] and
          report["sections"]["legacy"]["both_switches_on_matches_taa"] and
          all(count == 0 for count in forward["refusals"]) and
          all(count >= 1 for count in forward["taa_log_lines"]) and
          # "Not Off": the mode has to move real pixels, not the run-to-run noise
          # floor this section measures in the same run (1 px here).
          forward["taa_vs_off"]["changed_gt8"] > 1000 and
          # TAA trades high-frequency detail for stability, so the edge energy has
          # to drop: a jittered image without a resolve would raise it instead.
          # Measured through the mean Laplacian over edge pixels (the p99 gradient
          # ratio moves much less on a static scene: 0.9935 vs 0.8507).
          forward["vs_off"]["edge_laplacian_ratio"] < 0.95 and
          report["sections"]["compat"]["legacy_bool_matches_mode_capture"])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
