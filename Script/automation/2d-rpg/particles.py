"""Render live particles and compare with a stable emitter-free control.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/particles.py
"""
from __future__ import annotations

import time

import rpg_control as rpg
from PIL import Image
from world_text import changed_pixels, entity, selftest

SCENE = "Content/Scenes/FxScene.scene.json"
OUT_DIR = rpg.ROOT / "Engine" / "Saved" / "Automation" / "particles"


def shoot(name: str) -> Image.Image:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / name
    rpg.call("capture_screenshot", {"target": "presentation", "path": str(path), "warmup_frames": 2}, raw=True)
    return Image.open(path).convert("RGB")


def main() -> None:
    selftest()  # shared pixel checker: known-good, known-bad, unsupported input
    rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: rpg.call("scene.get_active").get("name") == "FxScene", 20.0, "FxScene active")
        time.sleep(1.5)
        active = [shoot(f"particles_{i}.png") for i in range(3)]
        emitter = entity("SparkEmitter")
        if not emitter:
            raise AssertionError("missing particle emitter")
        rpg.call("entity.destroy", {"id": int(emitter["id"])})
        control = shoot("particles_without_emitter.png")
        stable = shoot("particles_without_emitter_control.png")
        if changed_pixels(control, stable) != 0:
            raise ValueError("unsupported live scene: zero-input emitter-free control changes")
        counts = [changed_pixels(image, control) for image in active]
        if max(counts) < 40:
            raise AssertionError(f"particle emitter produced no visible effect: {counts}")
        print(f"particles OK: emitter changed {counts} pixels; emitter-free control stable")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
