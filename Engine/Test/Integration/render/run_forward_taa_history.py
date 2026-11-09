#!/usr/bin/env python3
"""Does Forward's TAA accumulate history, or resolve every frame from scratch?

Three observables, none of them "two frames differ" (TAA jitters, so consecutive
frames differ either way):

1. **Invalidation log.** History is created once per TaaStage ("first use") and
   dropped only on an event ("resized", "scene changed", ...). A run that resolves
   from scratch every frame would log one line per frame; a capture is ~470 frames,
   so the two are not close. The count is asserted against the frame budget, not
   against zero, because the strategy switch itself creates the pipeline twice.

2. **A one-frame step.** With a 0.9 history blend the newest sample contributes a
   tenth, so a one-frame step is smaller than the aliasing difference between the
   two modes -- but not tiny: on this scene even a tenth of a jittered sample moves
   ~8% of pixels by more than 8/255. The *deferred* strategy is the calibration:
   R-01 shipped it, so Forward is compared against it rather than against an
   invented absolute threshold.

3. **Mode difference.** Forward+TAA must be distinguishable from Forward+Off.

Same scene, same camera, one runtime config per case (the channel the pipeline's
settings actually read).
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_taa_parity as taa  # noqa: E402  (same directory, one capture implementation)
import run_aa_mode_parity as aa  # noqa: E402  (its runtime-config writer, one layout)

FORWARD = {"renderPipeline": {"target": "forward", "frame": 1}}
BASE_FRAME = 470
WARMUP = 460

def delta(left, right):
    difference = np.abs(left[:, :, :3].astype(np.int16) - right[:, :, :3].astype(np.int16))
    per_pixel = difference.max(axis=2)
    return {"changed_gt8": int((per_pixel > 8).sum()),
            "changed_gt0": int((per_pixel > 0).sum()),
            "max_abs": int(per_pixel.max()),
            "mean_abs": float(difference.mean())}

def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--mode", default="release", choices=["debug", "releasedbg", "release"])
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--scene", default=None)
    parser.add_argument("--width", type=int, default=480)
    parser.add_argument("--height", type=int, default=320)
    parser.add_argument("--pipelines", nargs="+", default=["forward", "deferred"],
                        choices=["forward", "deferred"])
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source_scene = root / (args.scene or "Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json")
    scene = taa.fixed_scene(root, source_scene, out, camera_position=(0.0, 2.0, 8.0),
                            name="history.scene.json")
    runtime_config = root / taa.RUNTIME_CONFIG
    saved_config = runtime_config.read_text(encoding="utf-8") if runtime_config.is_file() else None

    sections = {}
    try:
        for pipeline in args.pipelines:
            extra = FORWARD if pipeline == "forward" else {}
            frames = {}
            drops = {}
            for mode in ("off", "taa"):
                for offset in (0, 1):
                    label = f"{pipeline}-{mode}-{BASE_FRAME + offset}"
                    aa.write_runtime_config(runtime_config, mode=mode)
                    pixels, info = taa.capture(root, out, label, args, width=args.width,
                                               height=args.height, scene=scene,
                                               warmup=WARMUP, frame=BASE_FRAME + offset,
                                               aa_mode=mode, extra=extra)
                    frames[f"{mode}-{offset}"] = pixels
                    drops[mode] = info["taa_invalidations"]
            one_frame = delta(frames["taa-0"], frames["taa-1"])
            mode_delta = delta(frames["off-0"], frames["taa-0"])
            sections[pipeline] = {
                "frames": [BASE_FRAME, BASE_FRAME + 1],
                "off_one_frame_step": delta(frames["off-0"], frames["off-1"]),
                "taa_one_frame_step": one_frame,
                "taa_vs_off": mode_delta,
                "history_drops": drops,
                # One-frame step as a fraction of the mode difference: what a
                # 0.9 blend looks like, measured rather than assumed.
                "step_ratio": (one_frame["changed_gt8"] / mode_delta["changed_gt8"]
                               if mode_delta["changed_gt8"] else None),
                "frames_budget": WARMUP,
            }
    finally:
        if saved_config is not None:
            runtime_config.write_text(saved_config, encoding="utf-8")
        elif runtime_config.is_file():
            runtime_config.unlink()

    report = {"sections": sections}
    taa.write_json(out / "forward-taa-history-report.json", report)
    print(json.dumps(report, indent=2))

    forward = sections.get("forward")
    if forward is None:
        return 1
    failures = []
    # 1. History is created at startup and then kept: a per-frame reset would log
    #    ~one line per frame (the capture budget above).
    drops = [reason for reason in forward["history_drops"]["taa"]
             if reason == "first use"]
    if not 1 <= len(drops) <= 3:
        failures.append(f"history created {len(drops)} times (expected 1-3 at startup)")
    if len(forward["history_drops"]["taa"]) > forward["frames_budget"] // 10:
        failures.append("history is dropped per frame, not kept")
    # 2. Not Off.
    if forward["taa_vs_off"]["changed_gt8"] < 1000:
        failures.append("TAA is not distinguishable from Off; the resolve did not run")
    # 3. The deferred strategy is the calibration for what "accumulating" looks
    #    like on this scene: Forward must not step *more* than it does.
    control = sections.get("deferred")
    if control and control["step_ratio"] and forward["step_ratio"]:
        if forward["step_ratio"] > 1.6 * control["step_ratio"]:
            failures.append(f"one-frame step is {forward['step_ratio']:.2f}x the mode difference "
                            f"vs {control['step_ratio']:.2f}x on deferred: history is not "
                            "accumulating like the accepted implementation")
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        return 1
    print(f"forward: one-frame step {forward['taa_one_frame_step']['changed_gt8']} px "
          f"({forward['step_ratio']:.2f}x the mode difference), history created "
          f"{len(drops)}x over {forward['frames_budget']} frames")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
