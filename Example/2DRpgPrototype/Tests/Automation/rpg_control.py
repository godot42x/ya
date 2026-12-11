"""Drive the 2D RPG prototype through `./ya control` and read the town back."""

from __future__ import annotations

import json
import math
import os
import subprocess
import sys
import time
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT

# Shared control is supplied by the checkout’s locked editable tooling package.
from ya_tools.control import (
    RpcClient,
    RpcError,
    Session,
    attach,
    start as start_session,
    stop_matching,
)

PROJECT = "Example/2DRpgPrototype/2DRpgPrototype.yaproject"
TOWN_SCENE = "Content/Scenes/Town.scene.json"
CONTROL_PORT = 0
INTERACTIONS: list[dict] = []

# The instance this module started, if any. Closing this session ends exactly that
# process; stop() documents what happens when there is no session (a driver attached,
# or a fixture set CONTROL_PORT itself).
_SESSION: Session | None = None

# TilemapGround sits at (-16, -10). The player entity is the cell centre;
# Sprite2DComponent.pivot puts the feet on the cell's bottom edge, so the
# entity is not lifted above that centre.
TILEMAP_ORIGIN = (-16.0, -10.0)
FOOT_LIFT = 0.0
CELL = 1.0
START_CELL = (16, 10)


def cell_world(cell_x: int, cell_y: int) -> tuple[float, float]:
    x = TILEMAP_ORIGIN[0] + cell_x + 0.5 * CELL
    y = TILEMAP_ORIGIN[1] + cell_y + 0.5 * CELL + FOOT_LIFT
    return (x, y)


def _project_path() -> Path:
    """The project this run drives.

    PROJECT is deliberately writable: the save-isolation fixture points a run at a
    temporary descriptor so no test can touch the real campaign save, and it sets
    the same two module attributes a hand-run driver uses (PROJECT, CONTROL_PORT).
    """
    project = Path(PROJECT)
    return project if project.is_absolute() else ROOT / project


def start_instance(lifetime: float = 240.0, *, engine_args=()) -> Session:
    """Boot exactly one game instance and hand back the session that owns it.

    The instance is owned: whoever calls this must end it (the drivers do, in a
    `finally`). Attaching to an instance that is already there is the other half of
    the same call -- the engine refuses a second one per project anyway.
    """
    global _SESSION, CONTROL_PORT
    INTERACTIONS.clear()
    stop()
    try:
        session = start_session(_project_path(), "game", lifetime=lifetime,
                                engine_args=tuple(engine_args))
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))
    _SESSION = session
    CONTROL_PORT = session.port
    for note in session.notes:
        sys.stderr.write(note + "\n")
    return session


def start(enter: bool = True, lifetime: float = 240.0) -> "Path | None":
    """Boot one instance; returns its instance log path (None when unreported).

    The log is the authoritative record of events the UI may have scrolled past
    (battle outcome, loot), so callers that assert on those need the path.

    `lifetime` is the instance's wall-clock ceiling. A driver that plays several
    battles must ask for more: the ceiling ends the process mid-run and every later
    wait then fails with "the engine closed the connection", which reads like a game
    bug instead of a budget.
    """
    session = start_instance(lifetime)
    if enter:
        wait_until(lambda: scene_name() == "Title" or scene_name() == GAME_ENTRY_SCENE or None,
                   20.0, "boot scene")
        enter_game()
    return session.log_path


def start_title() -> "Path | None":
    """Boot one instance and leave the title screen up."""
    log = start(enter=False)
    if scene_name() != "Title":
        stop()
        raise SystemExit(f"expected the title screen after boot, got {scene_name()!r}")
    return log


TITLE_ENTRY = "TitleMenu"
GAME_ENTRY_SCENE = "Camp"


def scene_name() -> str:
    try:
        result = call("scene.get_active")
    except SystemExit:
        return ""
    return result.get("name", "") if isinstance(result, dict) else ""


def enter_game(timeout: float = 20.0) -> str:
    """Leave the title screen and return the scene the game opened.

    Every driver that plays the campaign starts from the real entry point: the
    title screen's New Game, not a state the test assumed the process booted in.
    A process already in the game is left alone, so callers stay idempotent.
    """
    current = scene_name()
    if current == GAME_ENTRY_SCENE:
        return current
    # The title's New Game now opens the intro; a driver that wants to play the
    # game skips the presentation and lands in the hub it was written against.
    call("scene.load", {"path": "ProjectContent://Scenes/Camp.scene.json"})
    return wait_until(lambda: scene_name() if scene_name() == GAME_ENTRY_SCENE else None,
                      timeout, "Camp after New Game")


def stop() -> None:
    """End the instance this run drives.

    Two cases, one meaning. When this module started the instance, the session owns it
    and closes it -- and that close never escalates past what it takes. When a driver
    attached instead (or a fixture set CONTROL_PORT itself), the project's live
    instance is ended by project: the RPG suite owns its project's instance for the
    duration of a run, and a leftover from a crashed run must not silently become the
    next test's subject.
    """
    global _SESSION, CONTROL_PORT
    if _SESSION is not None:
        try:
            notes = _SESSION.close()
        except RuntimeError as exc:
            # The instance refused to end. Keep the session (and the record) so a retry
            # is still possible, and say so instead of ending the run quietly.
            sys.stderr.write(f"{exc}\n")
            return
        for note in notes:
            sys.stderr.write(note + "\n")
        _SESSION = None
        CONTROL_PORT = 0
        return
    # No session in hand: a driver that attached, or a fixture that set CONTROL_PORT
    # itself. Stopping by project is what "end this run" means in both cases.
    try:
        report = stop_matching(_project_path(), "game")
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        sys.stderr.write(str(exc) + "\n")
        return
    for note in report.notes:
        sys.stderr.write(note + "\n")
    if report.all_stopped:
        # A surviving instance keeps its record, so the port handle stays meaningful.
        CONTROL_PORT = 0


def _client() -> RpcClient:
    """The client for the instance we are driving.

    CONTROL_PORT is the written-down handle: the save-isolation fixture redirects a
    run by setting PROJECT and CONTROL_PORT, so the port is the state that has to be
    honoured before any session object.
    """
    if _SESSION is not None:
        return _SESSION.client
    if CONTROL_PORT:
        return RpcClient(CONTROL_PORT)
    try:
        return attach(_project_path(), "game").client
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    """One native automation method, with this suite's own error policy.

    A failed automation call is reported as SystemExit on purpose: tolerant probes
    in the drivers guard it explicitly (a scene switch legitimately closes the
    socket), and turning it into a plain exception would let a probe that already
    handles failure kill a run instead.
    """
    try:
        result = RpcClient(port, timeout=timeout).method(method, params or {})
    except RpcError as exc:
        raise SystemExit(str(exc))
    return result if isinstance(result, dict) else {}


def command(port: int, name: str, args: dict | None = None, timeout: float = 60.0) -> object:
    """One registered script command (through the engine's invoke); raw JSON value."""
    try:
        return RpcClient(port, timeout=timeout).command(name, args or {})
    except RpcError as exc:
        raise SystemExit(str(exc))


def command_dict(port: int, name: str, args: dict | None = None, timeout: float = 60.0) -> dict:
    result = command(port, name, args, timeout)
    return result if isinstance(result, dict) else {}


def call(method: str, params: dict | None = None) -> object:
    INTERACTIONS.append({"method": method, "params": params or {}})
    try:
        return _client().command(method, params or {})
    except RpcError as exc:
        raise SystemExit(f"{method} failed: {exc}")


def _find_field(node: object, name: str) -> object | None:
    if isinstance(node, dict):
        if name in node:
            return node[name]
        for value in node.values():
            found = _find_field(value, name)
            if found is not None:
                return found
    return None


def _mounts_script(entity: dict, script_name: str) -> bool:
    components = entity.get("components")
    if not isinstance(components, dict):
        return False
    lua = components.get("LuaScriptComponent")
    if not isinstance(lua, dict):
        return False
    rows = lua.get("scripts")
    if not isinstance(rows, list):
        return False
    suffix = "/" + script_name
    for row in rows:
        if not isinstance(row, dict):
            continue
        reference = row.get("script")
        if not isinstance(reference, dict):
            continue
        path = reference.get("hint")
        if not isinstance(path, str):
            continue
        normalized = path.replace("\\", "/")
        if normalized == script_name or normalized.endswith(suffix):
            return True
    return False


def player_id() -> int:
    entities = call("entity.list")
    if not isinstance(entities, list):
        raise SystemExit(f"entity.list returned {type(entities).__name__}")
    for entity in entities:
        if isinstance(entity, dict) and _mounts_script(entity, "Player.lua"):
            return int(entity["id"])
    raise SystemExit("no entity has Player.lua mounted")


def player_position(entity_id: int) -> tuple[float, float]:
    component = call("component.get", {"id": entity_id, "type": "TransformComponent"})
    position = _find_field(component, "_position")
    if not isinstance(position, list) or len(position) < 2:
        raise SystemExit(f"TransformComponent has no _position: {component}")
    return (float(position[0]), float(position[1]))


def near(actual: tuple[float, float], expected: tuple[float, float], tol: float = 0.08) -> bool:
    return abs(actual[0] - expected[0]) <= tol and abs(actual[1] - expected[1]) <= tol


def wait_until(predicate, timeout: float, what: str):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = predicate()
        if last:
            return last
        time.sleep(0.05)
    raise SystemExit(f"timed out waiting for {what}; last={last!r}")


def reset_town() -> int:
    # The project default is now Camp. Dialogue/settings regression cases use
    # the original Town NPC because it owns the long-choice page.
    call("scene.load", {"path": TOWN_SCENE})
    start_pos = cell_world(*START_CELL)
    # Waiting on the position alone can be satisfied by the *outgoing* scene: the
    # camp spawn happens to share the town's start cell, so the check passes on a
    # frame where Town is not loaded yet and the next key press is dropped.
    wait_until(lambda: scene_name() if scene_name() == "Town" else None, 15.0,
               "Town active")

    def ready():
        try:
            entity_id = player_id()
        except SystemExit:
            return None
        position = player_position(entity_id)
        if near(position, start_pos):
            return entity_id
        return None

    return wait_until(ready, 15.0, f"player at {start_pos}")


def wait_rest(entity_id: int, timeout: float = 3.0) -> tuple[float, float]:
    """Wait until the player has stopped moving, then return the position.

    A press issued while the previous step is still sliding is buffered by the
    grid mover, so two presses can move the player two cells. Steps must start
    from rest for a one-cell step to be a one-cell step. Stability is measured
    by sampling, which avoids re-deriving the cell grid here.
    """

    stability = 3
    deadline = time.time() + timeout
    previous = player_position(entity_id)
    streak = 0
    while time.time() < deadline:
        time.sleep(0.12)
        current = player_position(entity_id)
        if near(current, previous):
            streak += 1
            if streak >= stability:
                return current
        else:
            streak = 0
        previous = current
    raise SystemExit(f"the player never came to rest; last={previous!r}")


OPPOSITE = {"W": "S", "S": "W", "A": "D", "D": "A",
            "Up": "Down", "Down": "Up", "Left": "Right", "Right": "Left"}


def step(entity_id: int, key: str, target: tuple[float, float],
         attempts: int = 3) -> tuple[float, float]:
    """One grid step, from rest, with the injection's own artifact handled.

    Two separate things can go wrong and they need different answers:

    * a press is dropped -- retried, because nothing moved;
    * a press lands twice -- the mover chains a step while the key still reads
      down, which a one-frame injected hold can do when the frame is long. That
      is the harness's key model, not the game's (a player's press lasts many
      frames); undoing the extra cell keeps the assertion about the game.
    """

    def arrived(where):
        return lambda: where if near(player_position(entity_id), where) else None

    origin = player_position(entity_id)
    for attempt in range(attempts):
        wait_rest(entity_id)
        origin = player_position(entity_id)
        call("input.inject_key", {"key": key, "action": "hold", "frames": 1})
        try:
            return wait_until(arrived(target), 2.4, f"step {key} to {target}")
        except SystemExit:
            moved = player_position(entity_id)
            if near(moved, origin):
                if attempt + 1 >= attempts:
                    raise
                continue
            # Overshot: walk the extra cell back and land on the target.
            back = OPPOSITE.get(key)
            if back is None:
                raise SystemExit(
                    f"step {key} landed on {moved} instead of {target} (was {origin})")
            call("input.inject_key", {"key": back, "action": "hold", "frames": 1})
            try:
                return wait_until(arrived(target), 2.4, f"step {back} back to {target}")
            except SystemExit:
                raise SystemExit(
                    f"step {key} overshot {target} and could not be corrected "
                    f"(now {player_position(entity_id)}, was {origin})")
    raise SystemExit(f"step {key} to {target}: the player never left {origin}")


def control(method: str, params: dict | None = None) -> object:
    """One native automation method on the instance we are driving."""
    if not CONTROL_PORT:
        raise RuntimeError("no automation control port")
    try:
        return RpcClient(CONTROL_PORT, timeout=30).method(method, params or {})
    except RpcError as exc:
        raise RuntimeError(str(exc))


NOTICE = ROOT / "Script/agent/ya_desktop_notice.py"


def notify(title: str, message: str, subtitle: str = "") -> None:
    """Tell the desktop this driver is about to move the real pointer.

    The suite sends its own notices around these tests, so a driver run under
    it (YA_RPG_SUITE=1) stays quiet to avoid double popups.
    """
    if os.environ.get("YA_RPG_SUITE") == "1":
        return
    try:
        subprocess.run([sys.executable, str(NOTICE), title, message, subtitle],
                       cwd=ROOT, capture_output=True, check=False)
    except OSError:
        pass


def pointer_center(observation: dict) -> tuple[float, float]:
    if not observation.get("visible"):
        raise ValueError(f"widget is hidden: {observation}")
    rect = observation.get("window_rect") or {}
    extent = observation.get("window_extent") or {}
    values = [float(rect.get(key, math.nan)) for key in ("x", "y", "w", "h")]
    x, y, width, height = values
    window_width, window_height = float(extent.get("w", 0)), float(extent.get("h", 0))
    if not all(math.isfinite(value) for value in (*values, window_width, window_height)):
        raise ValueError(f"invalid window geometry: {observation}")
    if width <= 0 or height <= 0 or x < -0.5 or y < -0.5 or x + width > window_width + 0.5 or y + height > window_height + 0.5:
        raise ValueError(f"widget is empty or outside the window: {observation}")
    return x + width / 2, y + height / 2


def click_widget(entry: str, widget: str) -> None:
    observation = call("game.ui.query", {"entry": entry, "widget": widget})
    if not isinstance(observation, dict):
        raise ValueError(f"game.ui.query returned {observation!r}")
    x, y = pointer_center(observation)
    call("input.inject_mouse", {"x": x, "y": y})
    call("input.inject_mouse", {"x": x, "y": y, "button": "left", "action": "down"})
    try:
        time.sleep(0.06)
    finally:
        call("input.inject_mouse", {"x": x, "y": y, "button": "left", "action": "up"})


def capture_evidence(case: str, stage: str, widgets: dict[str, list[str]], error: str | None = None) -> None:
    """Preserve observations before teardown, including a failed screenshot request."""
    directory = ROOT / "Engine/Saved/Automation/player-paths" / case
    directory.mkdir(parents=True, exist_ok=True)
    evidence = {"stage": stage, "error": error, "interactions": list(INTERACTIONS), "widgets": {}}
    for entry, names in widgets.items():
        for name in names:
            try:
                evidence["widgets"][f"{entry}.{name}"] = call("game.ui.query", {"entry": entry, "widget": name})
            except (Exception, SystemExit) as failure:
                evidence["widgets"][f"{entry}.{name}"] = {"error": str(failure)}
    try:
        image_path = directory / f"{stage}.png"
        evidence["capture"] = control("capture_screenshot", {
            "target": "presentation", "path": str(image_path), "warmup_frames": 2})
        from PIL import Image, ImageStat
        with Image.open(image_path) as image:
            gray = image.convert("L")
            low, high = gray.getextrema()
            variation = ImageStat.Stat(gray).stddev[0]
            evidence["image"] = {"width": image.width, "height": image.height,
                                 "range": [low, high], "stddev": variation}
            if high - low < 12 or variation < 2:
                raise RuntimeError("evidence screenshot is blank or nearly uniform")
    except (Exception, SystemExit) as failure:
        evidence["capture_error"] = str(failure)
    (directory / f"{stage}.json").write_text(json.dumps(evidence, ensure_ascii=False, indent=2), encoding="utf-8")
    if "capture_error" in evidence and error is None:
        raise RuntimeError(evidence["capture_error"])


def tap(key: str) -> None:
    call("input.inject_key", {"key": key, "action": "hold", "frames": 1})
