"""Drive GreedySnake: hit the wall, restart, pause in settings, then move again."""

from __future__ import annotations

import sys
import tempfile
import time
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT
PROJECT = "Example/GreedySnake/GreedySnake.yaproject"

from ya_tools.control import (  # noqa: E402  (the path bootstrap has to run first)
    RpcClient,
    RpcError,
    attach,
    start as start_session,
    stop_matching,
)

_PORT = 0


def _project() -> Path:
    return ROOT / PROJECT


def start() -> int:
    """Boot one game instance and return the port it serves."""
    global _PORT
    stop()
    try:
        session = start_session(_project(), "game", lifetime=240.0)
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))
    for note in session.notes:
        sys.stderr.write(note + "\n")
    _PORT = session.port
    return _PORT


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 30.0) -> dict:
    """One native automation method; a failure is a SystemExit, as the driver expects."""
    try:
        result = RpcClient(port, timeout=timeout).method(method, params or {})
    except RpcError as exc:
        raise SystemExit(str(exc))
    return result if isinstance(result, dict) else {}


def stop() -> None:
    """End the instance this driver started (an attached one is left alone)."""
    global _PORT
    try:
        report = stop_matching(_project(), "game")
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        sys.stderr.write(str(exc) + "\n")
        return
    for note in report.notes:
        sys.stderr.write(note + "\n")
    if report.all_stopped:
        _PORT = 0


def client() -> RpcClient:
    """The client for the instance we are driving."""
    if _PORT:
        return RpcClient(_PORT)
    try:
        return attach(_project(), "game").client
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))


def call(method: str, params: dict | None = None) -> object:
    try:
        return client().command(method, params or {})
    except RpcError as exc:
        raise SystemExit(f"{method} failed: {exc}")


def wait_until(predicate, timeout: float, what: str):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        last = predicate()
        if last:
            return last
        time.sleep(0.05)
    raise SystemExit(f"timed out waiting for {what}; last={last!r}")


def query(entry: str, widget: str | None = None) -> dict:
    params: dict = {"entry": entry}
    if widget is not None:
        params["widget"] = widget
    result = call("game.ui.query", params)
    if not isinstance(result, dict):
        raise SystemExit(f"game.ui.query returned {result!r}")
    return result


def heads() -> list[dict]:
    entities = call("entity.list")
    if not isinstance(entities, list):
        raise SystemExit(f"entity.list returned {type(entities).__name__}")
    return [entity for entity in entities if isinstance(entity, dict) and entity.get("name") == "SnakeHead"]


def head_x() -> float | None:
    found = heads()
    if len(found) != 1:
        return None
    component = call("component.get", {"id": int(found[0]["id"]), "type": "TransformComponent"})

    def find_position(node: object) -> list | None:
        if isinstance(node, dict):
            position = node.get("_position")
            if isinstance(position, list) and len(position) >= 1:
                return position
            for value in node.values():
                found_position = find_position(value)
                if found_position is not None:
                    return found_position
        return None

    position = find_position(component)
    if position is None:
        raise SystemExit(f"SnakeHead has no _position: {component}")
    return float(position[0])


def main() -> None:
    port = start()
    try:
        def score_ready():
            body = query("HUD", "Score")
            text = body.get("text") or ""
            if body.get("visible") and text.startswith("Score:"):
                return text
            return None

        wait_until(score_ready, 15.0, "HUD score")
        call("input.inject_key", {"key": "Right", "action": "hold", "frames": 1})

        def game_over():
            title = query("GameOver", "Title")
            if title.get("visible") and title.get("text") == "Game Over":
                return title
            return None

        wait_until(game_over, 12.0, "game over")
        shot = Path(tempfile.gettempdir()) / "greedy-snake-game-over.png"
        # A native automation method. `./ya control call` forwards script commands,
        # so this one goes through `--method` (or the client above).
        rpc(port, "capture_screenshot", {"path": str(shot), "target": "presentation", "warmup_frames": 2})
        if not shot.is_file() or shot.stat().st_size == 0:
            raise SystemExit(f"game over screenshot missing: {shot}")
        print(f"game over screenshot: {shot}")

        call("game.ui.click", {"entry": "GameOver", "widget": "Restart"})

        def restarted():
            score = query("HUD", "Score")
            panel = query("GameOver")
            if score.get("text") == "Score: 0" and not panel.get("visible") and head_x() is not None:
                return score["text"]
            return None

        wait_until(restarted, 5.0, "score back to 0")

        call("input.inject_key", {"key": "Escape", "action": "hold", "frames": 1})

        def settings_open():
            panel = query("Settings")
            if panel.get("visible"):
                return panel
            return None

        wait_until(settings_open, 3.0, "settings")
        held = head_x()
        if held is None:
            raise SystemExit("no single SnakeHead while settings is open")
        time.sleep(0.8)
        if head_x() != held:
            raise SystemExit(f"snake moved while settings paused the game: {held} -> {head_x()}")

        call("game.ui.click", {"entry": "Settings", "widget": "Fast"})
        speed = query("Settings", "SpeedValue")
        if speed.get("text") != "Speed: Fast":
            raise SystemExit(f"speed label is {speed!r}")

        call("game.ui.click", {"entry": "Settings", "widget": "Resume"})

        def settings_closed():
            panel = query("Settings")
            return panel if not panel.get("visible") else None

        wait_until(settings_closed, 3.0, "settings closed")

        def moved():
            x = head_x()
            if x is not None and x > held + 0.5:
                return x
            return None

        arrived = wait_until(moved, 3.0, "snake moving after resume")
        print(f"resumed: head x {held} -> {arrived}")
    finally:
        stop()


if __name__ == "__main__":
    main()
