"""R1: post-processing driven from gameplay.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/post_look.py

Loads the WorldText scene, whose LookDemo controller cycles looks on a timer.
The test screenshots the same view at two phases (neutral vs heavy exposure)
and checks the average brightness actually changed -- proving render.setLook
reached the pipeline from a script.
"""

from __future__ import annotations

import time

import rpg_control as rpg
from PIL import Image
from visual_metrics import check_look, selftest

SCENE = "Content/Scenes/WorldText.scene.json"
OUT_DIR = rpg.ROOT / "Engine" / "Saved" / "Automation" / "post-look"


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def shoot(name: str) -> Image.Image:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / name
    rpg.call("capture_screenshot", {"target": "presentation", "path": str(path), "warmup_frames": 4}, raw=True)
    return Image.open(path).convert("RGB")


def main() -> None:
    selftest()
    rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "WorldText" else None, 20.0, "WorldText active")
        # LookDemo windows: neutral 0-3, bright 3-6, grayscale 6-12. Each
        # screenshot costs about a second, so sample well inside each window.
        time.sleep(1.2)
        neutral = shoot("look_neutral.png")

        time.sleep(2.4)  # into the bright window (3-6)
        bright = shoot("look_bright.png")

        time.sleep(3.0)  # into the grayscale window (6-12)
        gray_img = shoot("look_gray.png")
        values = check_look(neutral, bright, gray_img)
        print(f"post look OK: brightness {values[0]:.1f} -> {values[1]:.1f}; saturation {values[2]:.1f} -> {values[3]:.1f}")

    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
