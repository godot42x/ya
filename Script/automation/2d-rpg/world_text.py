"""WT1: world-space text draws glyphs at a world position.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/world_text.py

Loads the WorldText scene, whose controller spawns two labels after a beat.
The test checks the label entities appear (Text2DComponent present, text set)
and that a screenshot shows non-background pixels where the labels sit.
"""

from __future__ import annotations

import sys
import time

from PIL import Image, ImageChops

import rpg_control as rpg

SCENE = "Content/Scenes/WorldText.scene.json"
OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "world-text" / "world_text.png"


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def entity(name: str) -> dict | None:
    for e in rpg.call("entity.list"):
        if isinstance(e, dict) and e.get("name") == name:
            return e
    return None


def text_of(entity_id: int) -> dict:
    return rpg.call("component.get", {"id": entity_id, "type": "Text2DComponent"})


def changed_pixels(before: Image.Image, after: Image.Image) -> int:
    if before.size != after.size or before.mode != "RGB" or after.mode != "RGB":
        raise ValueError("unsupported captures: require equal dimensions and RGB mode")
    histogram = ImageChops.difference(before, after).convert("L").histogram()
    return sum(histogram[1:])


def check_text_removal(before: Image.Image, after: Image.Image) -> int:
    count = changed_pixels(before, after)
    if count == 0:
        raise AssertionError("removing the label did not change any pixels")
    return count


def selftest() -> None:
    blank = Image.new("RGB", (32, 24))
    ink = blank.copy()
    ink.putpixel((12, 8), (255, 255, 255))
    assert changed_pixels(blank, blank) == 0
    assert check_text_removal(ink, blank) == 1
    for name, before, after, expected in [
        ("no glyphs", blank, blank, AssertionError),
        ("different extents", blank, Image.new("RGB", (16, 24)), ValueError),
        ("unsupported mode", blank, blank.convert("L"), ValueError),
    ]:
        try:
            check_text_removal(before, after)
        except expected:
            print(f"PASS known-bad/unsupported: {name}")
        else:
            raise AssertionError(f"checker accepted {name}")
    print("PASS known-good: stable background and visible glyph pixel")


def capture(path) -> Image.Image:
    params = {"target": "presentation", "path": str(path), "warmup_frames": 6}
    print(f"./ya control call --method capture_screenshot {params}")
    rpg.call("capture_screenshot", params, raw=True)
    with Image.open(path) as img:
        return img.convert("RGB")


def main() -> None:
    rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})

        def scene_up():
            return True if scene_name() == "WorldText" else None

        rpg.wait_until(scene_up, 20.0, "WorldText active")

        def labels_spawned():
            return True if entity("WT_Hello") and entity("WT_World") else None

        rpg.wait_until(labels_spawned, 15.0, "world text labels spawned")
        hello = entity("WT_Hello")
        print(f"WT_Hello id={hello['id']}")
        fields = text_of(int(hello["id"]))
        text = rpg._find_field(fields, "text")
        print(f"WT_Hello text={text!r}")
        if text != "Hello 123":
            raise SystemExit(f"unexpected text {text!r}")

        # LookDemo now shares this scene. Its final grayscale look starts at 6s;
        # wait beyond it so the independent label-removal control stays static.
        time.sleep(7.0)
        OUT.parent.mkdir(parents=True, exist_ok=True)
        visible = capture(OUT)
        stable = capture(OUT.with_name("world_text_control.png"))
        if changed_pixels(visible, stable):
            raise ValueError("unsupported live scene: zero-input captures are not stable")
        previous = stable
        for name in ("WT_Hello", "WT_World"):
            label = entity(name)
            if label is None:
                raise AssertionError(f"missing label {name}")
            rpg.call("entity.destroy", {"id": int(label["id"])})
            current = capture(OUT.with_name(f"without_{name}.png"))
            count = check_text_removal(previous, current)
            print(f"PASS {name}: removal changed {count} pixels")
            previous = current
        print("world text OK: zero-input stable, both labels change rendered pixels")
    finally:
        rpg.stop()


if __name__ == "__main__":
    if sys.argv[1:] == ["--selftest"]:
        selftest()
    elif sys.argv[1:]:
        raise SystemExit("usage: world_text.py [--selftest]")
    else:
        main()
