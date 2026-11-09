"""G1: progression -- the party growth rules, exercised in a running game.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/party_growth.py

Loads FxScene whose PartySelfTest controller runs the Party.lua contract once
and logs one line per check. The test reads those lines and fails on any FAIL.
Driving a full battle to a level-up is covered by progression.py; this pins the
growth math itself, which is what G1 is.
"""

from __future__ import annotations

import time
import re

import rpg_control as rpg

SCENE = "Content/Scenes/FxScene.scene.json"


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


EXPECTED = {"base_maxHp", "base_level", "level_up_once", "level2_maxHp", "hp_clamped", "roster_in_persist"}


def check_party_log(text: str) -> int:
    # Empty detail strings end directly at OK/FAIL after log whitespace trim.
    checks = re.findall(r"PartySelfTest (\w+) (OK|FAIL)(?:\s|$)", text)
    missing = EXPECTED - {tag for tag, _ in checks}
    if missing:
        raise AssertionError(f"party self-test incomplete: {sorted(missing)}")
    failures = [tag for tag, status in checks if status == "FAIL"]
    if failures:
        raise AssertionError(f"party checks failed: {failures}")
    return len(checks)


def selftest() -> None:
    good = "\n".join(f"PartySelfTest {tag} OK" for tag in sorted(EXPECTED))
    assert check_party_log(good) == 6
    assert check_party_log(good + "\n" + good) == 12
    for bad in (good.replace("roster_in_persist OK", "roster_in_persist FAIL"),
                good.replace("PartySelfTest roster_in_persist OK", ""),
                "unrelated log"):
        try:
            check_party_log(bad)
        except AssertionError:
            pass
        else:
            raise AssertionError("party checker accepted a known-bad log")
    print("party log selftest OK: empty detail, repeated run, missing/failed checks")


def main() -> None:
    selftest()
    log = rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FxScene" else None, 20.0, "FxScene active")
        time.sleep(1.5)
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    lines = [line.strip() for line in text.splitlines() if "PartySelfTest" in line]
    print("PartySelfTest lines:")
    for line in lines:
        print("  ", line.split("PartySelfTest", 1)[1].strip() if "PartySelfTest" in line else line)

    count = check_party_log(text)
    print(f"party growth OK ({count} checks passed)")


if __name__ == "__main__":
    main()
