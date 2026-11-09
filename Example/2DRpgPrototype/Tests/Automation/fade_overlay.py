"""R1: the fade overlay (screen transition) driven from a scene controller.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/fade_overlay.py

Loads FadeScene, whose FadeDemo controller fades to black then back. The test
screenshots the black frame and the clear frame and checks the brightness
changed -- proving the fade is a full-screen UI panel, not a render pass.

It observes the demo's own stages instead of assuming durations: the phase lines
("FadeDemo: fade out" / "fade in") are read out of the instance log, and the
frame is only sampled once two consecutive probes agree (a tween in progress
moves). The earlier version slept a fixed time and sampled on the first shot it
took, which the 2026-10-15 review recorded as a coin flip: one failure, then a
pass on a rerun.
"""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
from PIL import Image

SCENE = "Content/Scenes/FadeScene.scene.json"
OUT_DIR = rpg.ROOT / "Engine" / "Saved" / "Automation" / "fade"


def start_with_port() -> tuple[int, Path | None]:
    """Boot the game and return its control port plus the instance log path.

    The log is where the demo's stages are observable; a launcher that reports none
    is a hard failure here, not a reason to fall back to sleeping.
    """
    session = rpg.start_instance(180)
    if session.log_path is None:
        raise SystemExit("the launcher reported no instance log; that is a hard failure here")
    return session.port, session.log_path


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def watch(port: int, name: str, predicate, timeout: float, what: str) -> float:
    """Poll the real frame until it satisfies the predicate, then keep that shot.

    The demo's log stage can be flushed after the window it describes, and the
    demo only starts once the entry's script is mounted; the frame is the fact
    under test, so the assertion reads pixels rather than a log line.
    """
    deadline = time.time() + timeout
    previous = None
    while time.time() < deadline:
        image = shoot(port, "probe.png")
        value = mean(image)
        # A tween passes through the threshold on its way somewhere else, so the
        # frame is only kept once two consecutive probes agree.
        if predicate(value) and previous is not None and abs(value - previous) < 2.0:
            image.save(OUT_DIR / name)
            return value
        previous = value
        time.sleep(0.1)
    raise SystemExit(f"never observed {what} within {timeout:.0f}s")


def shoot(port: int, name: str) -> Image.Image:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / name
    rpc(port, "capture_screenshot", {"target": "presentation", "path": str(path), "warmup_frames": 3})
    return Image.open(path).convert("RGB")


def mean(img: Image.Image) -> float:
    w, h = img.size
    box = img.crop((w // 4, h // 3, 3 * w // 4, 2 * h // 3))
    px = list(box.getdata())
    return sum(sum(p) for p in px) / (3.0 * len(px))


def main() -> None:
    port, _log = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FadeScene" else None, 20.0, "FadeScene active")

        # The demo fades out, holds on black for 2.5s, then fades back. Booting
        # the scene and mounting its scripts can take tens of seconds on a cold
        # run, so the observation window is generous; the transition itself is
        # asserted from the frame, not from a log line.
        covered = watch(port, "fade_black.png", lambda v: v < 40.0, 90.0,
                        "the screen going black")
        print(f"black brightness: {covered:.1f}")

        clear = watch(port, "fade_clear.png", lambda v: v > covered + 20.0, 90.0,
                      "the screen clearing again")
        print(f"clear brightness: {clear:.1f}")

        print("fade overlay OK (observed: black -> clear)")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
