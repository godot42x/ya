"""A1: the audio subsystem from gameplay.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/audio.py

Loads FadeScene (whose AudioDemo controller plays music and a click on confirm)
and checks the audio device opened and the clips decoded. The proof is in the
log: a headless machine logs "no device" and stays silent, a machine with audio
logs the device and each decoded clip. The test asserts the device line and the
decode lines, which is what the acceptance ("no crash without a device; sound
with one") turns on.
"""

from __future__ import annotations

import os
import time

import rpg_control as rpg

SCENE = "Content/Scenes/FadeScene.scene.json"


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def main() -> None:
    if os.environ.get("YA_AUDIO_DIAGNOSTICS") != "1":
        raise ValueError("audio acceptance requires YA_AUDIO_DIAGNOSTICS=1")
    log = rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FadeScene" else None, 20.0, "FadeScene active")
        # Confirm presses fire the UI click through audio.play.
        for _ in range(3):
            rpg.call("input.inject_key", {"key": "Space", "action": "hold", "frames": 1})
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
    if any("no device" in line for line in audio_lines):
        raise ValueError("unsupported audio acceptance: no playback device")
    failures = [line for line in audio_lines if "failed:" in line]
    if failures:
        raise SystemExit(f"audio playback failed: {failures}")
    decoded = [line for line in audio_lines if "loaded" in line]
    voices = [line for line in audio_lines if "voice started" in line]
    if not decoded or not voices:
        raise SystemExit("audio did not demonstrate decoding AND a queued/resumed voice; set YA_AUDIO_DIAGNOSTICS=1")
    print(f"audio decode and playback start OK: {len(decoded)} clips, {len(voices)} voices; listening/bus/crossfade not verified")


if __name__ == "__main__":
    main()
