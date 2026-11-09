"""R1: post-processing driven from gameplay.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/post_look.py

Loads the WorldText scene, whose LookDemo controller cycles looks on a timer.
The test screenshots the same view at two phases (neutral vs heavy exposure)
and checks the average brightness actually changed -- proving render.setLook
reached the pipeline from a script.
"""

from __future__ import annotations

import time

import rpg_control as rpg
from PIL import Image

SCENE = "Content/Scenes/WorldText.scene.json"
OUT_DIR = rpg.ROOT / "Engine" / "Saved" / "Automation" / "post-look"


def start_with_port() -> int:
    return rpg.start_instance(180).port


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def shoot(port: int, name: str) -> Image.Image:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / name
    rpc(port, "capture_screenshot", {"target": "presentation", "path": str(path), "warmup_frames": 4})
    return Image.open(path).convert("RGB")


def mean_brightness(img: Image.Image) -> float:
    # Ignore the black letterbox band; sample the centre where the board is.
    w, h = img.size
    box = img.crop((w // 4, h // 3, 3 * w // 4, 2 * h // 3))
    px = list(box.getdata())
    return sum(sum(p) for p in px) / (3.0 * len(px))


def main() -> None:
    port = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "WorldText" else None, 20.0, "WorldText active")
        # LookDemo windows: neutral 0-3, bright 3-6, grayscale 6-12. Each
        # screenshot costs about a second, so sample well inside each window.
        time.sleep(1.2)
        neutral = mean_brightness(shoot(port, "look_neutral.png"))
        print(f"neutral brightness: {neutral:.1f}")

        time.sleep(2.4)  # into the bright window (3-6)
        bright = mean_brightness(shoot(port, "look_bright.png"))
        print(f"bright brightness:  {bright:.1f}")

        time.sleep(3.0)  # into the grayscale window (6-12)
        gray_img = shoot(port, "look_gray.png")
        gray = mean_brightness(gray_img)

        def saturation(img: Image.Image) -> float:
            w, h = img.size
            box = img.crop((w // 4, h // 3, 3 * w // 4, 2 * h // 3))
            px = list(box.getdata())
            return sum((max(p) - min(p)) for p in px) / len(px)

        sat_neutral = saturation(Image.open(OUT_DIR / "look_neutral.png").convert("RGB"))
        sat_gray = saturation(gray_img)
        print(f"neutral saturation: {sat_neutral:.1f}")
        print(f"gray saturation:    {sat_gray:.1f}")

        if bright <= neutral * 1.15:
            raise SystemExit(f"exposure look did not brighten ({neutral:.1f} -> {bright:.1f})")
        if sat_gray >= sat_neutral * 0.5:
            raise SystemExit(f"grayscale look did not desaturate ({sat_neutral:.1f} -> {sat_gray:.1f})")
        print("post look OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
