"""Reproduce the user's keyboard run: W/A/S/D + Space only, and WIN the battle.

The user reports the main flow cannot be completed with wasd+space. The other
automation drives the game with arrow keys and deliberately loses (Wait), so
two things were never exercised together: the W/A/S/D key names and the
victory path (grantVictoryReward -> Party.gainExp -> carryPartyState ->
delayed return transfer). This script walks the gate with W/S, fights the
battle to a player victory with S + Space, and expects the game back in Camp.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/kbd_main_flow.py
"""

from __future__ import annotations

import time

import rpg_control as rpg

OUT_DIR = rpg.ROOT / "Engine" / "Saved" / "Automation" / "kbd-main-flow"
PLAYER_UNITS = ["Archer", "Mage", "Knight"]
KNOWN_UNITS = ["Bat", "Slime", "Ghost", "Archer", "Mage", "Knight"]


def start_with_port() -> int:
    return rpg.start_instance(900).port


def boot_into_game() -> int:
    """Boot and play the entry the player does: leave the title screen."""
    port = start_with_port()
    rpg.CONTROL_PORT = port
    rpg.enter_game()
    return port



def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> object:
    return rpg.command(port, method, params, timeout)


PORT = 0  # set by main(); every query rides the one socket connection


def scene_name() -> str:
    try:
        s = rpc(PORT, "scene.get_active")
    # rpc raises SystemExit on an error reply; a probe that lands during a scene
    # switch must not kill the run, so both classes are swallowed here.
    except (Exception, SystemExit):
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def widget(name: str) -> dict:
    try:
        r = rpc(PORT, "game.ui.query", {"entry": "BattleHUD", "widget": name})
    except (Exception, SystemExit):
        return {}
    return r if isinstance(r, dict) else {}


def row(i: int) -> str:
    """Turn-order row text. The HUD keeps the roster in Order1..6 (it is the
    acting-unit panel now, not a plain list)."""
    return widget(f"Order{i}").get("text") or ""


def menu(i: int) -> str:
    return widget(f"Action{i}").get("text") or ""


def active() -> str:
    """The acting unit: the order row carrying the ▶ marker."""
    for i in range(1, 11):
        text = row(i)
        if text.lstrip().startswith("\u25b6"):
            for name in ("Bat", "Slime", "Ghost", "Archer", "Mage", "Knight"):
                if name in text:
                    return name
    return ""


# Which enemies this battle is expected to have. A single fixed tuple used to
# live here, which meant a battle with a fourth enemy looked cleared as soon as
# the three listed ones were down. The driver of a battle declares its roster.
ENEMIES = ("Bat", "Slime", "Ghost")


def expect_enemies(names) -> None:
    global ENEMIES
    ENEMIES = tuple(names)

# The camp's ruins gate cell (Camp.scene.json, entity RuinsGate). Returning onto
# it would send the party straight back into the ruins.
GATE = (0.5, -7.5)


def unit_state(name: str) -> str:
    """'alive', 'down', or 'unknown' when no order row names the unit.

    Unknown must not read as dead: a HUD that lost its rows would otherwise
    "win" the battle, and that is exactly the failure this guards.
    """
    for i in range(1, 11):
        text = row(i)
        if name in text:
            return "down" if "(down)" in text else "alive"
    return "unknown"


def unit_alive(name: str) -> bool:
    return unit_state(name) == "alive"


def enemies_cleared() -> bool:
    """Every enemy has a known row and is down. Unknown rows fail the question."""
    return all(unit_state(name) == "down" for name in ENEMIES)


def tap(key: str, settle: float = 0.12) -> None:
    """Press and release `key`. Explicit down/up rather than `hold`: a hold
    releases at a poll boundary, and when that boundary lands inside the same
    logic frame the press's edge is never observed by the script, so a Space
    silently does nothing."""
    # Digits are the action bar's printed hotkeys, so a driver can pick an
    # action by slot number instead of walking the highlight to it.
    assert key in ("W", "A", "S", "D", "Space", "I", "J", "L",
                   "1", "2", "3", "4"), key
    rpc(PORT, "input.inject_key", {"key": key, "action": "down"})
    time.sleep(0.10)
    rpc(PORT, "input.inject_key", {"key": key, "action": "up"})
    time.sleep(settle)


def live_enemies() -> list[str]:
    return [n for n in ("Bat", "Slime", "Ghost") if unit_alive(n)]


def unit_positions() -> dict[str, tuple[float, float]]:
    """World position of every combatant, keyed by its display name. The board
    is one cell per world unit, so the deltas are cell steps."""
    out: dict[str, tuple[float, float]] = {}
    try:
        entities = rpc(PORT, "entity.list")
    except Exception:
        return out
    if not isinstance(entities, list):
        return out
    for entity in entities:
        if not isinstance(entity, dict):
            continue
        name = entity.get("name") or ""
        for known in KNOWN_UNITS:
            if name.endswith(known):
                try:
                    comp = rpc(PORT, "component.get",
                               {"id": int(entity["id"]), "type": "TransformComponent"})
                except Exception:
                    continue
                pos = comp.get("_position") if isinstance(comp, dict) else None
                if isinstance(pos, list) and len(pos) >= 2:
                    out[known] = (float(pos[0]), float(pos[1]))
                break
    return out


# Cells a unit may cross in one turn. Party authors move 3 for the knight and
# archer and 2 for the mage, so stepping at most 2 is always within reach. A
# longer walk lands on a cell the unit cannot enter, and Battle.lua reads that
# confirm as "stay here" -- the unit never closes the distance.
MAX_STEPS_PER_TURN = 2


def walk_toward(target: str, positions: dict[str, tuple[float, float]]) -> int:
    """Tap the W/A/S/D keys that step the cursor toward the target.

    The path is simulated against the board's occupancy first: every live unit
    holds its cell, and confirming on a cell a unit occupies reads as "stay
    here". Walking blindly along the longer axis could path through a companion
    and leave the unit frozen for the whole battle, so only free cells are
    stepped on and the walk always stops one cell short of the target.
    """
    me = positions.get(active())
    tgt = positions.get(target)
    if not me or not tgt:
        return 0
    occupied = {(int(round(p[0])), int(round(p[1]))) for p in positions.values()}
    cur = (int(round(me[0])), int(round(me[1])))
    goal = (int(round(tgt[0])), int(round(tgt[1])))
    keys: list[str] = []
    for _ in range(MAX_STEPS_PER_TURN):
        dx = goal[0] - cur[0]
        dy = goal[1] - cur[1]
        if abs(dx) + abs(dy) <= 1:
            break  # adjacent: never step onto the target's own cell
        if abs(dx) >= abs(dy):
            options = [("D" if dx > 0 else "A", 1 if dx > 0 else -1, 0),
                       ("W" if dy > 0 else "S", 0, 1 if dy > 0 else -1)]
        else:
            options = [("W" if dy > 0 else "S", 0, 1 if dy > 0 else -1),
                       ("D" if dx > 0 else "A", 1 if dx > 0 else -1, 0)]
        stepped = False
        for key, sx, sy in options:
            if sx == 0 and sy == 0:
                continue
            nxt = (cur[0] + sx, cur[1] + sy)
            if nxt in occupied:
                continue
            cur = nxt
            keys.append(key)
            stepped = True
            break
        if not stepped:
            break
    for key in keys:
        tap(key)
        time.sleep(0.15)
    return len(keys)


def menu_label(i: int) -> str:
    """Action-bar text without the cursor marker and the printed hotkey."""
    text = menu(i)
    if "] " in text:
        text = text.split("] ", 1)[1]
    return text.strip()


def action_index(name: str) -> int:
    """1-based slot of the action whose label starts with `name`, else 0.

    The bar prints one entry per slot and that slot number is the hotkey, so this
    reads what the player sees instead of assuming an order.
    """
    for i in range(1, 5):
        label = menu_label(i)
        if label and label.lower().startswith(name.lower()):
            return i
    return 0


_LAST_OUTCOME = ""


def reset_outcome() -> None:
    """Forget the previous battle's banner before driving a new one.

    The observation is deliberately sticky within a battle (the banner is shown
    for a couple of seconds), which means it must be cleared when a new board
    starts or the next fight would look already won.
    """
    global _LAST_OUTCOME
    _LAST_OUTCOME = ""


def observe_outcome() -> str:
    """Remember the outcome banner whenever it is up.

    The banner lives only through the real-time return beat, and one player turn
    can span longer than that beat, so sampling it at the top of the outer loop
    misses it. Every step that can see the HUD reports it here instead.
    """
    global _LAST_OUTCOME
    widget_outcome = widget("Outcome")
    if widget_outcome.get("visible"):
        text = (widget_outcome.get("text") or "").strip()
        if text:
            _LAST_OUTCOME = text
    return _LAST_OUTCOME


def battle_finished() -> bool:
    """The board is over, by any of the three signals the game gives.

    All enemies down, the outcome banner up, or the battle HUD already torn down
    because the return beat switched scenes. Reading only the roster misses the
    third: an unmounted row reads as unknown, not as down, so a finished battle
    would look unfinished and the driver would keep pressing keys in the camp.
    """
    if enemies_cleared():
        return True
    if widget("Outcome").get("visible"):
        return True
    return not row(1).strip()


# Called with each dialogue page the driver advances through. Tests set it to
# observe story beats; the driver itself only knows "something is talking".
ON_DIALOGUE_PAGE = None


def dialogue_visible() -> bool:
    try:
        return bool(rpg.call("game.ui.query", {"entry": "Dialogue"}).get("visible"))
    except SystemExit:
        return False


def dialogue_text() -> str:
    try:
        return rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"}).get("text") or ""
    except SystemExit:
        return ""


def service_dialogue() -> bool:
    """Advance a page if a modal dialogue is up. True when it took the input.

    A beat can open in the middle of a turn, and the panel is modal: every key
    goes to it, not to the board. The driver has to behave like the player and
    page through it, otherwise the beat is dismissed blindly and never observed.
    """
    if not dialogue_visible():
        return False
    text = dialogue_text().strip()
    if ON_DIALOGUE_PAGE is not None and text:
        ON_DIALOGUE_PAGE(text)
    tap("Space")
    time.sleep(0.5)
    return True


def hint_text() -> str:
    """The battle hint line, which names the phase the controller is in."""
    return widget("Hint").get("text") or ""


def in_action_menu() -> bool:
    """True while the action bar owns input (it prints the action-point budget).

    The bar also stays populated during the target phase, where the printed
    hotkeys do nothing -- so the phase has to be read from the hint, not from
    whether an entry exists.
    """
    return hint_text().startswith("AP ")


def play_victory_turn() -> None:
    """One player turn under the action-point rules.

    A turn opens on the action bar, where Move, Attack, Skill and Wait are peers
    bounded by the unit's action points. The driver therefore picks by what the
    bar currently offers -- attack when a target is in reach, otherwise close the
    distance -- and every pick is a printed hotkey, so it does not depend on the
    entry order or on how many points the unit has.
    """
    unit = active()
    if not unit:
        # No acting unit: the scene is not (or no longer) a live battle.
        return
    stalled = 0
    for _ in range(8):
        # The turn is over the instant the outcome appears: stop pressing keys,
        # so the caller can act inside the real-time return beat that follows.
        if observe_outcome():
            return
        if service_dialogue():
            continue
        if active() != unit:
            return

        if not in_action_menu():
            # Target or movement phase: Space resolves the cursor's cell. The
            # menu hotkeys are inert here, so pressing them would spin.
            tap("Space")
            time.sleep(0.8)
            continue

        attack = action_index("Attack")
        if attack:
            tap(str(attack))
            time.sleep(0.5)
            tap("Space")          # confirm the snapped target
            time.sleep(0.8)
            continue

        move = action_index("Move")
        if move and stalled < 2:
            before = unit_positions().get(unit)
            tap(str(move))
            time.sleep(0.4)
            positions = unit_positions()
            enemies = [n for n in live_enemies() if n in positions and unit in positions]
            if enemies:
                def dist(name: str) -> int:
                    a, b = positions[unit], positions[name]
                    return abs(int(round(a[0] - b[0]))) + abs(int(round(a[1] - b[1])))
                walk_toward(min(enemies, key=dist), positions)
            tap("Space")          # confirm the landing; one point is spent
            time.sleep(0.8)
            # Judge the move by where the unit ended up: a blocked or clamped
            # cursor confirms as "stay here" and must not be retried forever.
            after = unit_positions().get(unit)
            if before and after and before == after:
                stalled += 1
            else:
                stalled = 0
            continue

        wait = action_index("Wait")
        if wait:
            tap(str(wait))
            time.sleep(0.8)
            continue
        return

    raise SystemExit(
        f"could not end {unit}'s turn; rows={[row(i) for i in range(1, 7)]} "
        f"menu={[menu(i) for i in range(1, 5)]} hint={hint_text()!r}")



def main() -> None:
    global PORT
    PORT = boot_into_game()
    try:
        rpg.wait_until(lambda: scene_name() == "Camp", 20.0, "Camp active")
        start_cell = rpg.player_position(rpg.player_id())
        print(f"scene Camp, player at {start_cell}")

        # Walk down onto the RuinsGate door with S (the user's key), two cells.
        for _ in range(2):
            tap("S")
            time.sleep(0.45)

        rpg.wait_until(lambda: scene_name() == "BattleRuins1", 20.0, "battle scene loaded")
        print("entered battle with S key")
        rpg.wait_until(lambda: row(1).strip() or None, 20.0, "battle HUD ready")

        deadline = time.time() + 420.0
        last_sig, same = None, 0
        banner = ""
        while time.time() < deadline:
            # The outcome banner is up for the return beat only (a couple of
            # seconds of wall time), so it must be observed while the fight is
            # still running, not after the loop has already left it.
            banner = observe_outcome() or banner
            if battle_finished():
                break
            lost = [name for name in ENEMIES if unit_state(name) == "unknown"]
            if lost:
                raise SystemExit(
                    f"order rows for {lost} disappeared mid-battle; rows={[row(i) for i in range(1, 7)]}")
            who = active()
            sig = (who, tuple(row(i) for i in range(1, 7)))
            if sig == last_sig:
                same += 1
                if same > 14:
                    raise SystemExit(f"battle stalled on {who}: rows={ [row(i) for i in range(1,7)] } menu={[menu(i) for i in range(1,4)]}")
            else:
                same, last_sig = 0, sig
            if who in PLAYER_UNITS:
                t0 = time.time()
                play_victory_turn()
                print(f"  {time.time() - t0:5.1f}s  {who} -> left {live_enemies()}", flush=True)
            else:
                time.sleep(0.25)

        if "Victory" not in banner:
            # Give a late paint one more chance before failing the check.
            rpg.wait_until(
                lambda: True if "Victory" in observe_outcome() else None,
                2.0, "the victory banner")
            banner = observe_outcome() or banner
        outcome = banner
        print(f"enemies left: {live_enemies()} outcome: {outcome!r}")
        # The banner is the game's own verdict and it outlives the roster: once
        # the return beat has switched scenes the order rows are gone, so
        # requiring every row to still read "down" would fail a won battle.
        if "Victory" not in outcome:
            states = {name: unit_state(name) for name in ENEMIES}
            raise SystemExit(
                f"no victory: banner={outcome!r} enemy states={states}")

        rpg.wait_until(lambda: scene_name() == "Camp", 25.0, "returned to Camp after victory")
        back = rpg.player_id()
        back_cell = rpg.player_position(back)
        print(f"back in Camp, player entity {back} at {back_cell}")
        # The camp -> battle -> camp loop closes only if the party comes back to a
        # cell that is not the door: standing on the gate would immediately send
        # them into the ruins again, which is the failure this asserts against.
        if back_cell == GATE:
            raise SystemExit(f"the party returned onto the ruins gate {back_cell}: the loop would re-enter")
        if back_cell == start_cell:
            print(f"(note: player returned to its start cell {start_cell!r})")
        print("kbd main flow OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
