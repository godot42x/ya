"""Shadow-path parity probe: does one ShadowSettings mean one thing on all three paths?

The bias is expressed in shadow TEXELS and every path now scales it by its own cascade texel
(Common/ShadowBias.slang). That is a claim about three shaders agreeing, and the only way to
check it is to render the same scene through each strategy and compare the shadow the settings
produce -- not the shading, which differs by design.

What it measures, per pipeline (deferred / forward), shadows ON vs shadows OFF:

    shadow_px   pixels that go dark only because the shadow map says so
    acne        of those, the ones far from any shadow edge or silhouette -- a lit surface that
                darkened on its own. Two thresholds: >12 levels (a failed tap) and >4 (a partial
                one). Both must be 0.
    extent      the shadow area relative to the other pipeline: same settings + same law means
                the same contact behaviour, so this number should be ~1.0

Usage (needs the engine; no build):

    uv run --python 3.12 python Engine/Test/Integration/render/path_parity_probe.py \
        --scene Example/HelloMaterial/Content/Scenes/ShadowStability.scene.json \
        --runtime-bin build/macosx/arm64/release/ya-runtime --out /tmp/path-parity

Both pipelines are driven through the automation pipeline switch: keys
`smoke.renderPipeline.target` (Forward|Deferred) and `smoke.renderPipeline.frame` (host tick at
which the switch happens -- 1 means "from the beginning", which is what a static comparison
needs).
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bias_margin_probe as probe  # capture plumbing, luminance, dilate, open_ground

CAPTURE_FRAME = 40

# Which light class the run exercises. The point path is the R-05c case: its slack used to be
# clamp(bias*farPlane, 0.001, 0.02), a constant world distance, so a point light had no contact
# shadow. "old-equivalent" values below reproduce that constant through the texel law so that the
# before/after can be measured on one binary.
LIGHT_CLASSES = {
    "directional": {"directionalEnabled": True, "pointLightEnabled": False},
    "point": {"directionalEnabled": False, "pointLightEnabled": True, "maxPointLightShadows": 3},
    "spot": {"directionalEnabled": False, "pointLightEnabled": False, "spotLightShadowsEnabled": True,
             "maxShadowedSpotLights": 3},
}

# One scene, one camera, one shadow setup. Only the pipeline differs.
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

PIPELINES = ("Deferred", "Forward")


def run(scene: str, out: Path, tag: str, pipeline: str, shadows: bool, runtime_bin: str | None,
        retry_seconds: float, filter_name: str | None = None, lights: str = "directional",
        bias_texels: float | None = None, normal_bias_texels: float | None = None) -> Path:
    shadow = dict(BASE_SHADOW)
    shadow.update(LIGHT_CLASSES[lights])
    if not shadows:
        # The reference frame turns off exactly the class under test.
        if lights == "directional":
            shadow["directionalEnabled"] = False
        elif lights == "point":
            shadow["pointLightEnabled"] = False
        else:
            shadow["spotLightShadowsEnabled"] = False
    if filter_name:
        shadow["filter"] = filter_name
    if bias_texels is not None:
        shadow["biasTexels"] = bias_texels
    if normal_bias_texels is not None:
        shadow["normalBiasTexels"] = normal_bias_texels
    document = {
        "shadow": shadow,
        # Switch at the first host tick, so the whole capture runs in the requested strategy.
        "smoke": {"renderPipeline": {"target": pipeline, "frame": 1}},
        "screenshot": {"target": "viewport", "frame": CAPTURE_FRAME},
    }
    config = out / f"{tag}.json"
    config.write_text(json.dumps(document, indent=1))
    png = out / f"{tag}.png"
    log = out / f"{tag}.log"
    # info, not warn: the proof that the pipeline switched is an INFO line (see
    # pipeline_from_log), and a comparison that cannot prove which pipeline rendered is
    # worthless.
    probe.run_capture(scene, config, str(png), str(log), CAPTURE_FRAME, runtime_bin, retry_seconds,
                      log_level="info")
    return png


def pipeline_from_log(path: Path) -> str:
    """The log is the only proof the switch happened: a silently ignored key would make both
    runs the same pipeline and every number below would "agree" for the wrong reason.

    Matches the line AppAutomation emits: "Automation queued render pipeline switch to <Name>
    at frame <tick>".
    """
    text = path.read_text(errors="replace")
    marker = "render pipeline switch to "
    index = text.rfind(marker)
    if index < 0:
        return "not-switched"
    return text[index + len(marker):].split()[0]


def analyse(off: Path, on: Path, label: str) -> dict:
    off_l = probe.luminance(str(off))
    on_l = probe.luminance(str(on))
    delta = off_l - on_l
    shadow = delta > 12.0
    open_region = probe.open_ground(off_l, probe.dilate(shadow, 16), 24)
    open_px = int(open_region.sum())
    result = {
        "pipeline": label,
        "shadow_px": int(shadow.sum()),
        "open_px": open_px,
        "acne_strong_px": int(((delta > 12.0) & open_region).sum()),
        "acne_faint_px": int(((delta > 4.0) & open_region).sum()),
        "open_delta_mean": round(float(delta[open_region].mean()), 4) if open_px else 0.0,
    }
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", required=True)
    parser.add_argument("--out", default="/tmp/path-parity")
    parser.add_argument("--runtime-bin", default=None)
    parser.add_argument("--retry-seconds", type=float, default=600.0)
    parser.add_argument("--lights", default="directional", choices=sorted(LIGHT_CLASSES),
                        help="which light class to measure; point is the R-05c case")
    parser.add_argument("--normal-bias-texels", type=float, default=None,
                        help="override the normal offset (texels); 0 isolates the depth slack")
    parser.add_argument("--bias-texels", type=float, default=None,
                        help="override the depth slack, e.g. 61 reproduces the old constant world "
                             "slack of the point path on this scene")
    parser.add_argument("--filter", default=None, choices=["hard", "pcf_low", "pcf_high"],
                        help="override the shadow filter; hard removes filtering so any residual "
                             "ratio is a value difference, not a filtering difference")
    args = parser.parse_args()

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    measured = []
    for pipeline in PIPELINES:
        tag = pipeline.lower()
        print(f"[{pipeline}] capturing ...", flush=True)
        on = run(args.scene, out, f"{tag}-shadows-on", pipeline, True, args.runtime_bin, args.retry_seconds,
                 args.filter, args.lights, args.bias_texels, args.normal_bias_texels)
        off = run(args.scene, out, f"{tag}-shadows-off", pipeline, False, args.runtime_bin, args.retry_seconds,
                  args.filter, args.lights, None, args.normal_bias_texels)
        seen = pipeline_from_log(out / f"{tag}-shadows-on.log")
        if seen != pipeline:
            print(f"warning: asked for {pipeline} but the log says {seen}; the pipeline switch may "
                  f"not have taken effect, and every comparison below would be meaningless",
                  file=sys.stderr)
        measured.append(analyse(off, on, pipeline))

    print()
    header = f"{'pipeline':10s} {'shadow_px':>10s} {'acne>12':>8s} {'acne>4':>8s} {'open_mean':>10s}"
    print(header)
    for row in measured:
        print(f"{row['pipeline']:10s} {row['shadow_px']:10d} {row['acne_strong_px']:8d} "
              f"{row['acne_faint_px']:8d} {row['open_delta_mean']:10.4f}")

    if len(measured) == 2 and measured[0]["shadow_px"] > 0:
        ratio = measured[1]["shadow_px"] / measured[0]["shadow_px"]
        print()
        print(f"extent ratio forward/deferred = {ratio:.3f}")
        print("same settings, same law -> the shadow footprint should be the same size; the two")
        print("pipelines shade differently, so only the SHADOW is compared, not the pixels.")

    payload = {"scene": args.scene, "base_shadow": BASE_SHADOW, "capture_frame": CAPTURE_FRAME,
               "rows": measured}
    (out / "path_parity.json").write_text(json.dumps(payload, indent=1))
    print(f"\nwrote {out / 'path_parity.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
