"""A1: the audio subsystem from gameplay.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/audio.py

Loads FadeScene (whose AudioDemo controller plays music and a click on confirm)
and checks the audio device opened and the clips decoded. The proof is in the
log: a headless machine logs "no device" and stays silent, a machine with audio
logs the device and each decoded clip. The test asserts the device line and the
decode lines, which is what the acceptance ("no crash without a device; sound
with one") turns on.
"""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg

SCENE = "Content/Scenes/FadeScene.scene.json"


def start_with_port() -> tuple[int, Path]:
    session = rpg.start_instance(120)
    return session.port, session.log_path


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def main() -> None:
    port, log = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FadeScene" else None, 20.0, "FadeScene active")
        # Confirm presses fire the UI click through audio.play.
        for _ in range(3):
            rpc(port, "invoke", {"name": "input.inject_key",
                                 "args": {"key": "Space", "action": "hold", "frames": 1}})
            time.sleep(0.3)
        time.sleep(1.0)
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    audio_lines = [line for line in text.splitlines() if "audio:" in line]
    print("audio log lines:")
    for line in audio_lines[-8:]:
        print("  ", line.strip())

    if not audio_lines:
        raise SystemExit("no audio log lines at all: the subsystem did not run")
    has_device = any("device ready" in line for line in audio_lines)
    no_device = any("no device" in line for line in audio_lines)
    if not (has_device or no_device):
        raise SystemExit("audio ran but neither opened a device nor reported none")
    if has_device:
        decoded = [line for line in audio_lines if "loaded" in line]
        if not decoded:
            raise SystemExit("device opened but no clip decoded")
        print(f"device opened; {len(decoded)} clip(s) decoded")
    else:
        print("no audio device; subsystem degraded silently (expected headless)")
    print("audio OK")


if __name__ == "__main__":
    main()
