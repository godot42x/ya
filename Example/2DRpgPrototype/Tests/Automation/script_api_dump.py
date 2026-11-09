"""Refresh (or verify) the Lua API dump from a live runtime.

`script.apiList` is the engine's own registry projected as data, so the stubs in
Content/LuaStubs are derived, never hand-written. This script is the refresh tool:

  uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/script_api_dump.py            # rewrite api.json + stubs
  uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/script_api_dump.py --check    # fail when they are stale

Run it after adding or documenting a script function; the offline guard
(test_script_stubs.py) keeps the stubs honest between refreshes.
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT

# The shared control plane owns the connection and the instance lifecycle.
from ya_tools.control import (  # noqa: E402  (the path bootstrap has to run first)
    RpcError,
    start as start_session,
)

PROJECT = ROOT / "Example/2DRpgPrototype"
PROJECT_FILE = PROJECT / "2DRpgPrototype.yaproject"
API_JSON = PROJECT / "Content/LuaStubs/api.json"
STUB_LUA = PROJECT / "Content/LuaStubs/ya_api.lua"
GENERATOR = ROOT / "Script/agent/ya_lua_stubs.py"


def dump_live() -> list[dict]:
    """Ask a live runtime for its own script API registry."""
    try:
        session = start_session(PROJECT_FILE, "game", lifetime=180.0)
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(f"could not start the runtime:\n{exc}")
    for note in session.notes:
        sys.stderr.write(note + "\n")
    try:
        try:
            data = session.command("script.apiList")
        except RpcError as exc:
            raise SystemExit(f"script.apiList failed:\n{exc}")
        if isinstance(data, dict) and "result" in data:
            data = data["result"]
        if not isinstance(data, list) or not data:
            raise SystemExit(f"unexpected script.apiList payload: {str(data)[:200]}")
        # Documentation is compiled out on distribution builds: writing stubs from
        # that payload would silently erase every summary.
        missing = [f"{e.get('module')}.{e.get('name')}" for e in data
                   if not str(e.get("summary") or "").strip()]
        if missing:
            raise SystemExit(
                "this build has script documentation compiled out (YA_SCRIPT_DOC_ENABLED=0); "
                f"rebuild with --ya_script_doc=on first (undocumented: {', '.join(missing[:3])}...)")
        return data
    finally:
        for note in session.close():
            sys.stderr.write(note + "\n")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail instead of rewriting")
    args = parser.parse_args(argv)

    live = dump_live()
    rendered = json.dumps(live, indent=2) + "\n"

    if args.check:
        current = API_JSON.read_text(encoding="utf-8") if API_JSON.exists() else ""
        if current != rendered:
            print(f"{API_JSON} is stale; run {Path(__file__).name} and commit the result", file=sys.stderr)
            return 1
        result = subprocess.run([sys.executable, str(GENERATOR), "--from-dump", str(API_JSON), "--check"],
                                cwd=ROOT, text=True, capture_output=True)
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            return 1
        print(f"script API is up to date ({len(live)} functions)")
        return 0

    API_JSON.parent.mkdir(parents=True, exist_ok=True)
    API_JSON.write_text(rendered, encoding="utf-8")
    result = subprocess.run([sys.executable, str(GENERATOR), "--from-dump", str(API_JSON)],
                            cwd=ROOT, text=True, capture_output=True)
    sys.stdout.write(result.stdout + result.stderr)
    if result.returncode != 0:
        return result.returncode
    print(f"refreshed from the live registry ({len(live)} functions)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
