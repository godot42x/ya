"""R1: the fade overlay (screen transition) driven from a scene controller.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/fade_overlay.py

Loads FadeScene, whose FadeDemo controller fades to black then back. The test
screenshots the clear frame and the black frame and checks the brightness
changed -- proving the fade is a full-screen UI panel, not a render pass.
"""

from __future__ import annotations

import time

import rpg_control as rpg
from PIL import Image
from visual_metrics import check_fade, selftest
from world_text import entity

SCENE = "Content/Scenes/FadeScene.scene.json"
OUT_DIR = rpg.ROOT / "Engine" / "Saved" / "Automation" / "fade"


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def shoot(name: str) -> Image.Image:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / name
    rpg.call("capture_screenshot", {"target": "presentation", "path": str(path), "warmup_frames": 3}, raw=True)
    return Image.open(path).convert("RGB")


def main() -> None:
    selftest()
    log = rpg.start()
    def phase_seen(phase: str) -> bool:
        return f"FadeDemo: {phase}" in log.read_text(encoding="utf-8", errors="replace")
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FadeScene" else None, 20.0, "FadeScene active")
        # FadeScene also demonstrates particles. Remove that independent source
        # of motion before requiring a stable zero-input transition control.
        emitter = entity("SparkEmitter")
        rpg.call("entity.destroy", {"id": int(emitter["id"])})
        rpg.wait_until(lambda: phase_seen("fade out"), 10.0, "fade-out request")
        time.sleep(0.7)  # authored 0.5s tween, within its 5s black hold
        black = shoot("fade_black.png")
        if phase_seen("fade in"):
            raise ValueError("unsupported timing: screenshot missed the black hold")
        rpg.wait_until(lambda: phase_seen("done"), 12.0, "fade-in completion")
        back = shoot("fade_back.png")
        stable = shoot("fade_clear.png")
        dark, visible = check_fade(black, back, stable)
        print(f"fade overlay OK: black={dark:.1f}, clear={visible:.1f}; zero-input stable")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
