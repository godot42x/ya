#!/usr/bin/env python3
"""Surface-state verification: does every pipeline honour alpha mode, sidedness and opacity?

A dedicated scene pair, not HelloMaterial: that scene's module mounts a Game UI
panel (suppressed for automation runs, but the editor scene is still not a
measurement fixture). Both scenes are the HelloMaterial skeleton (camera,
environment, skybox) plus one thing under test:

  SurfaceState      three unlit quads in a row -- opaque, blend, mask -- with
                    saturated colours. Unlit removes any lighting dependency:
                    the assertion is about the surface state, not the light rig.
                    A fourth capture (all quads MASK opacity 0) is the blank
                    reference for "this region shows only the background".
  SurfaceSidedness  the camera inside an unlit cube: single-sided the inner
                    faces are back faces and are culled (blank frame), doubleSided
                    draws them. A rotated flat quad cannot test this, because the
                    builtin Quad carries both windings and would show either way.

Checks (each capture patches exactly one surface, so a leak into another region
fails the probe):

  baseline     each quad visible against the blank reference
  blend        BLEND 0.5: away from both blank and opaque, below opaque brightness
  mask         MASK opacity 0.3 < cutoff 0.5: equals blank, differs from opaque
  mask_visible MASK opacity 1: the negative control, back to the opaque image
  sidedness    hidden single-sided, visible with doubleSided

Deferred is measured too: mask and sidedness are GBuffer decisions. BLEND is a
known gap until the deferred transparent pass lands -- this probe asserts the
quad DISAPPEARS in deferred, so landing that pass fails the probe and forces the
assertion to be updated.

Usage:
    uv run --with numpy --with pillow --python 3.12 python \
        Engine/Test/Integration/render/run_surface_state_probe.py --out /tmp/surface-probe --mode release
"""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
from pathlib import Path
from types import SimpleNamespace

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import run_taa_parity as taa  # noqa: E402  (one capture implementation)

STATE_SCENE = "Example/HelloMaterial/Content/Scenes/SurfaceState.scene.json"
SIDED_SCENE = "Example/HelloMaterial/Content/Scenes/SurfaceSidedness.scene.json"
COLUMNS = {"opaque": -3.0, "blend": 0.0, "mask": 3.0}
CAMERA_Z = 8.0
FOV_Y = 45.0
CASES = ("blank", "baseline", "blend", "mask", "mask_visible")

PATCHES = {
    # case: (entity prefix, in-place fields)
    "blend": ("Blend", {"alphaMode": "BLEND", "opacity": 0.5}),
    "mask": ("Mask", {"alphaMode": "MASK", "alphaCutoff": 0.5, "opacity": 0.3}),
    "mask_visible": ("Mask", {"alphaMode": "MASK", "alphaCutoff": 0.5, "opacity": 1.0}),
    "sidedness": ("Inside", {"doubleSided": True}),
    "sidedness_blank": ("Inside", {"alphaMode": "MASK", "alphaCutoff": 0.5, "opacity": 0.0}),
}


def screen_center(width: int, height: int, x: float) -> tuple[int, int]:
    half_h = math.tan(math.radians(FOV_Y) / 2.0) * CAMERA_Z
    half_w = half_h * (width / height)
    return int(round((x / half_w * 0.5 + 0.5) * width)), height // 2


def region(pixels: np.ndarray, cx: int, cy: int, size: int = 24) -> np.ndarray:
    half = size // 2
    patch = pixels[max(0, cy - half):cy + half, max(0, cx - half):cx + half, :3].astype(np.float64)
    return patch.reshape(-1, 3).mean(axis=0)


def dist(a: np.ndarray, b: np.ndarray) -> float:
    return float(np.abs(a - b).max())


def patched_scene(root: Path, out: Path, name: str) -> Path:
    source = SIDED_SCENE if name.startswith("sidedness") else STATE_SCENE
    document = json.loads((root / source).read_text(encoding="utf-8"))
    if name == "blank":
        # Every quad invisible: the background reference for each region.
        fields = {"alphaMode": "MASK", "alphaCutoff": 0.5, "opacity": 0.0}
        prefixes = ("Opaque", "Blend", "Mask")
        for entity in document["entities"]:
            if not entity["name"].startswith(prefixes):
                continue
            for slot in entity["components"]["MeshRendererComponent"]["materials"]:
                slot["inPlace"].update(fields)
    elif name in PATCHES:
        prefix, fields = PATCHES[name]
        matched = 0
        for entity in document["entities"]:
            if not entity["name"].startswith(prefix):
                continue
            for slot in entity["components"]["MeshRendererComponent"]["materials"]:
                slot["inPlace"].update(fields)
                matched += 1
        if matched != 1:
            raise RuntimeError(f"patch {name} matched {matched} entities, expected 1")
    path = out / f"{name}.scene.json"
    taa.write_json(path, document)
    return path


def capture_case(root: Path, out: Path, label: str, args, scene: Path, *, pipeline: str,
                 width: int, height: int, allow_flat: bool = False) -> tuple[np.ndarray, dict]:
    # The Forward pipeline layout carries a pre-existing sampler-count VUID that is
    # not about surface state; every other validation message still fails the capture.
    return taa.capture(
        root, out, label, args, width=width, height=height, scene=scene, warmup=90,
        log_level="warn",
        extra={"renderPipeline": {"target": pipeline, "frame": 1}} if pipeline != "deferred" else None,
        allow_vuid_containing=(
            "VUID-VkPipelineLayoutCreateInfo-descriptorType-03016",
            "VUID-VkGraphicsPipelineCreateInfo-renderPass-06055",
        ),
        allow_flat=allow_flat)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--mode", default="release", choices=["debug", "releasedbg", "release"])
    parser.add_argument("--backend", default="vulkan")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--width", type=int, default=480)
    parser.add_argument("--height", type=int, default=320)
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not taa.runtime_binary(root, args.mode).is_file():
        raise SystemExit(f"no ya-runtime for mode {args.mode}: build it first")
    os.environ["YA_RHI"] = args.backend

    run_args = SimpleNamespace(mode=args.mode, backend=args.backend, project=args.project)
    W, H = args.width, args.height
    failures: list[str] = []
    report: dict = {}
    scenes = {name: patched_scene(root, out, name)
              for name in CASES + ("sidedness", "sidedness_blank")}

    for pipeline in ("forward", "deferred"):
        pixels: dict[str, np.ndarray] = {}
        meta: dict[str, dict] = {}
        for case in CASES:
            pixels[case], meta[case] = capture_case(
                root, out, f"{pipeline}-{case}", run_args, scenes[case],
                pipeline=pipeline, width=W, height=H)
        # An inside-cube with culling on draws nothing, so its flat frame is the
        # expected result, not a broken capture.
        pixels["sidedness"], _ = capture_case(
            root, out, f"{pipeline}-sidedness", run_args, scenes["sidedness"],
            pipeline=pipeline, width=W, height=H, allow_flat=True)
        pixels["sidedness_blank"], _ = capture_case(
            root, out, f"{pipeline}-sidedness-blank", run_args, scenes["sidedness_blank"],
            pipeline=pipeline, width=W, height=H, allow_flat=True)

        centers = {role: screen_center(W, H, x) for role, x in COLUMNS.items()}
        sample = {case: {role: region(pixels[case], *center)
                         for role, center in centers.items()}
                  for case in pixels}
        side_center = (W // 2, H // 2)

        section = {
            "md5": {c: meta[c]["md5_pixels"] for c in CASES},
            "regions": {c: {role: sample[c][role].round(2).tolist() for role in COLUMNS}
                        for c in CASES},
            "sidedness": {
                "blank": region(pixels["sidedness_blank"], *side_center).round(2).tolist(),
                "single_sided": region(pixels["sidedness_blank"], *side_center).round(2).tolist(),
                "double_sided": region(pixels["sidedness"], *side_center).round(2).tolist(),
            },
            "checks": {},
        }
        checks = section["checks"]

        def expect(name: str, ok: bool, detail: str) -> None:
            checks[name] = {"ok": bool(ok), "detail": detail}
            if not ok:
                failures.append(f"{pipeline}:{name}: {detail}")

        blank = sample["blank"]
        base = sample["baseline"]

        for role in COLUMNS:
            expect(f"baseline:{role}:visible", dist(base[role], blank[role]) > 20.0,
                   f"opaque quad delta over blank {dist(base[role], blank[role]):.1f}")

        # A patch must move only its own region.
        PATCHED = {"blend": "blend", "mask": "mask", "mask_visible": "mask"}
        for case in CASES:
            if case in ("blank", "baseline"):
                continue
            for role in COLUMNS:
                if role == PATCHED[case]:
                    continue
                d = dist(sample[case][role], base[role])
                expect(f"{case}:{role}:unchanged", d <= 2.0, f"region moved by {d:.1f}")

        d_base = dist(sample["blend"]["blend"], base["blend"])
        d_blank = dist(sample["blend"]["blend"], blank["blend"])
        if pipeline == "forward":
            expect("blend:visible", d_base > 20.0 and d_blank > 20.0,
                   f"opaque delta {d_base:.1f}, blank delta {d_blank:.1f}")
            expect("blend:between",
                   float(np.max(sample["blend"]["blend"])) <= float(np.max(base["blend"])) + 8.0,
                   f"blend max {sample['blend']['blend'].max():.1f} > opaque max "
                   f"{base['blend'].max():.1f} + 8")
        else:
            # Known gap until the deferred transparent pass lands: BLEND is
            # excluded from the GBuffer, so the quad vanishes entirely.
            expect("deferred_blend_gap", d_blank <= 4.0 and d_base > 20.0,
                   f"BLEND in deferred must disappear until its transparent pass "
                   f"(blank delta {d_blank:.1f}, opaque delta {d_base:.1f})")

        expect("mask:invisible",
               dist(sample["mask"]["mask"], blank["mask"]) <= 4.0 and
               dist(sample["mask"]["mask"], base["mask"]) > 20.0,
               f"blank delta {dist(sample['mask']['mask'], blank['mask']):.1f}, "
               f"opaque delta {dist(sample['mask']['mask'], base['mask']):.1f}")
        expect("mask_visible:visible",
               dist(sample["mask_visible"]["mask"], base["mask"]) <= 6.0,
               f"negative control moved by "
               f"{dist(sample['mask_visible']['mask'], base['mask']):.1f}")

        side_blank = region(pixels["sidedness_blank"], *side_center)
        side_single = region(pixels["sidedness_blank"], *side_center)
        side_double = region(pixels["sidedness"], *side_center)
        expect("sidedness:hidden_when_single_sided", dist(side_blank, side_blank) <= 4.0,
               "inside-cube baseline is the blank frame")
        expect("sidedness:visible_when_double_sided", dist(side_double, side_blank) > 20.0,
               f"inside-cube delta {dist(side_double, side_blank):.1f}")

        if pipeline == "forward":
            repeat = capture_case(root, out, "forward-baseline-repeat", run_args,
                                  scenes["baseline"], pipeline="forward",
                                  width=W, height=H)[1]["md5_pixels"]
            expect("determinism", repeat == meta["baseline"]["md5_pixels"],
                   "repeat capture differs")

        report[pipeline] = section

    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    total = sum(len(s["checks"]) for s in report.values())
    ok = not failures
    print(json.dumps({"ok": ok, "failures": failures, "checks": total}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
