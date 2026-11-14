"""P1: a scene transition is driven by the fade's report and holds input.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/transition_gate.py

Camp's ruins gate fades the screen to black, switches to the battle scene, and
the destination fades back in. Three things are asserted, all on observed stage
signals rather than guessed sleeps:

  * the gate entry is hidden while the camp is idle (nothing blocks input in a
    scene nobody is leaving);
  * stepping onto the door raises the gate, and while it is raised the world
    takes no input -- a held key moves nobody, and a panel hotkey opens nothing;
  * the screen is actually black at that stage (a screenshot taken because the
    gate is up, not because some wall-clock duration was assumed to have passed);
  * the switch lands (the battle scene is active) and the gate is gone with the
    scene it belonged to.

Before this protocol, the door counted the same duration down on the game clock
while the overlay tweened on real time: with a scale factor the two diverged, and
a paused world never switched at all.
"""

from __future__ import annotations

import time

import rpg_control as rpg

GATE = "RuinsGate"
BATTLE_SCENE = "BattleRuins1"
# Camp's gate is authored with a one-second cover (Tools/make_maps.py).
FADE_SECONDS = 1.0
# The destination overlay's authored intro fade (Content/UI/FadeOverlay.yaui.json).
INTRO_FADE_SECONDS = 0.35
COVER_PATH = rpg.ROOT / "Engine" / "Saved" / "Automation" / "transition-gate" / "covered.png"
UNCOVERED_PATH = rpg.ROOT / "Engine" / "Saved" / "Automation" / "transition-gate" / "uncovered.png"
SETTLED_PATH = rpg.ROOT / "Engine" / "Saved" / "Automation" / "transition-gate" / "settled.png"

PORT = 0


def start_with_port() -> int:
    """Boot the game and return its control port.

    `capture_screenshot` is an automation-control method, not a script API: it is
    reached with `./ya control call --method`, or through `rpg.rpc` here, which is the
    same native-method entry. The rest of this test uses script commands.
    """
    return rpg.start_instance(240).port


def boot_into_game() -> int:
    """Boot and play the entry the player does: leave the title screen."""
    port = start_with_port()
    rpg.CONTROL_PORT = port
    rpg.enter_game()
    return port


def rpc(method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(PORT, method, params, timeout)


def scene_name() -> str:
    try:
        summary = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return summary.get("name") if isinstance(summary, dict) else ""


def entry_visible(entry: str) -> bool:
    try:
        result = rpg.call("game.ui.query", {"entry": entry})
    except SystemExit:
        return False
    return bool(result.get("visible")) if isinstance(result, dict) else False


def player_cell() -> tuple[float, float]:
    return rpg.player_position(rpg.player_id())


def hold(key: str) -> None:
    rpg.call("input.inject_key", {"key": key, "action": "hold", "frames": 1})


def frame_stats(image) -> tuple[float, float, int]:
    """Mean, standard deviation and max of the middle third, in luma.

    Mean alone cannot tell a flat cover from a dark destination: the dungeon
    board measures about as dark as the gate's black overlay. What separates
    them is structure -- the cover is uniform, the destination has tiles,
    sprites and a HUD -- so the stddev and the brightest pixel carry the claim.
    """
    from PIL import ImageStat
    width, height = image.size
    gray = image.convert("L").crop((width // 4, height // 3, 3 * width // 4, 2 * height // 3))
    stats = ImageStat.Stat(gray)
    return stats.mean[0], stats.stddev[0], stats.extrema[0][1]


def brightness(image) -> float:
    return frame_stats(image)[0]


def covered_frame(port: int, path) -> float:
    from PIL import Image
    deadline = time.time() + FADE_SECONDS + 2.0
    last = 255.0
    while time.time() < deadline:
        rpc("capture_screenshot", {"target": "presentation", "path": str(path), "warmup_frames": 1})
        last = brightness(Image.open(path))
        if last < 80.0:
            return last
        time.sleep(0.05)
    return last


def uncovered_frame(port: int, path, covered_std: float) -> tuple[float, float, int]:
    from PIL import Image
    deadline = time.time() + INTRO_FADE_SECONDS + 4.0
    last_std = 0.0
    last = (0.0, 0.0, 0)
    while time.time() < deadline:
        rpc("capture_screenshot",
            {"target": "presentation", "path": str(path), "warmup_frames": 1})
        last = frame_stats(Image.open(path))
        # Structure appearing is the uncover; requiring two probes to agree keeps
        # a half-faded frame from standing in for the destination.
        if last[1] > covered_std + 10.0 and abs(last[1] - last_std) < 2.0:
            return last
        last_std = last[1]
        time.sleep(0.05)
    return last


def expect(condition: bool, what: str) -> None:
    if not condition:
        raise SystemExit(f"FAILED: {what}")
    print(f"  ok: {what}")


def main() -> None:
    global PORT
    PORT = boot_into_game()
    try:
        rpg.wait_until(lambda: scene_name() == "Camp" or None, 20.0, "Camp active")
        expect(not entry_visible("TransitionGate"), "the gate is hidden while the camp is idle")

        # The gate entity sits two cells south of the spawn.
        rpg.tap("S")
        time.sleep(0.45)
        rpg.wait_until(lambda: True if scene_name() == "Camp" else None, 3.0, "still in Camp")
        rpg.tap("S")

        # Step onto the door and watch the transition from inside it. The loop is
        # a signal chase, not a sleep: it stops at the first stage it sees and
        # reports what it observed at each one.
        stages = []
        moved_while_blocked = False
        on_door = None
        started = time.time()
        while time.time() - started < FADE_SECONDS + 6.0:
            name = scene_name()
            if name and name != "Camp":
                stages.append(f"switched:{name}")
                break
            if name == "Camp":
                gate_up = entry_visible("TransitionGate")
                position = player_cell()
                if on_door is None:
                    on_door = position
                if gate_up:
                    if "gate-raised" not in stages:
                        stages.append("gate-raised")
                        # Same stage, one screenshot: the cover is what the
                        # player sees while the gate holds input.
                        covered = covered_frame(PORT, COVER_PATH)
                        stages.append("screenshot")
                    # Input must do nothing for as long as the gate is up. The
                    # verdict is taken only when the gate is still up after the
                    # injection: a gate that closed in between would make the
                    # player's legitimate first step look like a leak.
                    # Read the cell only while the camp is the active scene: once
                    # the gate hands over, there is no Player script to ask.
                    in_camp = scene_name() == "Camp"
                    before = player_cell() if in_camp else None
                    hold("Left")
                    hold("I")
                    time.sleep(0.05)
                    if in_camp and scene_name() == "Camp" and entry_visible("TransitionGate"):
                        if not rpg.near(player_cell(), before):
                            moved_while_blocked = True
                            break
                    if scene_name() == "Camp" and entry_visible("Inventory"):
                        raise SystemExit("FAILED: the bag opened while the gate held input")
                    continue
            time.sleep(0.02)

        expect("gate-raised" in stages, f"the door raised the gate (stages: {stages})")
        expect("screenshot" in stages, "captured the covered screen while the gate was up")
        expect(not moved_while_blocked, "held input moved nobody while the gate was up")
        expect(scene_name() == BATTLE_SCENE, f"the switch landed in {BATTLE_SCENE} (got {scene_name()!r})")
        expect(not entry_visible("TransitionGate"), "the gate unmounted with the camp it belonged to")

        # The covered frame is really dark, measured on the screenshot the stage
        # above triggered rather than on a frame we hoped to catch. The uncovered
        # frame comes from the same transition: the destination's overlay has its
        # own authored intro fade, so waiting that out is a known duration, not a
        # guess about when a switch happens. Two frames one second apart say the
        # tween has settled -- a still-fading screen would move between them.
        try:
            from PIL import Image
            covered_mean, covered_std, _covered_max = frame_stats(Image.open(COVER_PATH))
            expect(covered_mean < 80.0,
                   f"the screen was covered at the gate stage (mean {covered_mean:.1f})")
            uncovered_mean, uncovered_std, uncovered_max = uncovered_frame(
                PORT, UNCOVERED_PATH, covered_std)
            time.sleep(0.2)
            rpc("capture_screenshot",
                {"target": "presentation", "path": str(SETTLED_PATH), "warmup_frames": 2})
            settled_mean, settled_std, _settled_max = frame_stats(Image.open(SETTLED_PATH))
            # The battle board is a dark dungeon, so the bar is "the flat cover is
            # gone", not an absolute brightness.
            expect(uncovered_std > covered_std + 10.0,
                   f"the destination uncovered the screen (structure {covered_std:.1f} -> "
                   f"{uncovered_std:.1f}, max {uncovered_max}, mean {uncovered_mean:.1f})")
            expect(abs(settled_std - uncovered_std) < 3.0,
                   f"the uncover had settled (structure {uncovered_std:.1f} -> {settled_std:.1f})")
        except ImportError:
            print("  skip: PIL absent, brightness not measured")

        # A request that is superseded while it waits must not land. Step onto
        # the gate again (a fresh one-second window) and switch scenes from
        # outside that window: the door's pending switch must not drag the player
        # into the battle scene it asked for.
        rpc("invoke", {"name": "scene.load",
                       "args": {"path": "ProjectContent://Scenes/Camp.scene.json"}})
        rpg.wait_until(lambda: scene_name() == "Camp" or None, 20.0, "back in Camp")
        rpg.tap("S")
        time.sleep(0.45)
        rpg.tap("S")
        rpg.wait_until(lambda: True if entry_visible("TransitionGate") else None, 3.0,
                       "the gate is up for the second transition")
        rpc("invoke", {"name": "scene.load",
                       "args": {"path": "ProjectContent://Scenes/FxScene.scene.json"}})
        rpg.wait_until(lambda: scene_name() == "FxScene" or None, 20.0, "FxScene asked for last")
        # Give the superseded request more than its own window to prove it is gone.
        time.sleep(FADE_SECONDS + 2.0)
        expect(scene_name() == "FxScene",
               f"the superseded request never landed (scene is {scene_name()!r})")
        expect(not entry_visible("TransitionGate"), "the new scene's gate is down")

        print("VERIFY: the fade reports the switch and the gate holds input until it lands")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
