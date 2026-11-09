#!/usr/bin/env python3
"""Verify the backend switch contract: a persisted request is what the next launch obeys.

The engine cannot swap a backend in place (see RenderRuntime::requestAPIChange): the request is
recorded, persisted to the runtime config document under render.apiRequested, and the next launch
picks it up unless YA_RHI overrides it. This script proves that last sentence end to end, which is
the only shape switching has -- one launch per case, no RPC, no in-place swap.

Cases:
  opengl-requested   store "OpenGL"  -> the launch must come up on OpenGL
  vulkan-requested   store "Vulkan"  -> the launch must come up on Vulkan
  impossible-request store "direct3d12" -> the launch must warn and fall back to the default
  nothing-requested  no stored value -> the default backend

Each case asserts on the device banner the backend itself logs, and on the absence of the other
backend's banner, so "came up on GL" is not inferred from an exit code.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys

DEFAULT_BACKEND = "Vulkan"
# What each backend prints once, at device creation. The Vulkan side has no single banner line,
# so this is the instance-created message; the GL side has a real banner.
BANNERS = {"Vulkan": "Vulkan instance created successfully", "OpenGL": "OpenGLRender: "}


def read_config(path):
    if not path.is_file():
        return None
    return path.read_text(encoding="utf-8")


def write_requested(path, value):
    """Set render.apiRequested, keeping every other key of the document."""
    document = {}
    if path.is_file():
        document = json.loads(path.read_text(encoding="utf-8"))
    render = document.setdefault("render", {})
    if value is None:
        render.pop("apiRequested", None)
    else:
        render["apiRequested"] = value
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


def launch(root, out, name):
    """Run the app once with no YA_RHI, so only the persisted request can decide the backend."""
    log_path = out / f"{name}.log"
    command = [
        "xmake", "run", "ya-runtime",
        "--ya-project=Example/HelloMaterial/HelloMaterial.yaproject",
        "--exit-after-frame=20", "--max-lifetime-seconds=120", "--log-level=info",
    ]
    env = os.environ.copy()
    env.pop("YA_RHI", None)
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT,
                                   start_new_session=os.name != "nt")
        try:
            code = process.wait(timeout=180)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(process.pid)], check=False)
            else:
                os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=15)
            return None, f"timed out; see {log_path}"
    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    if code != 0:
        return None, f"exit={code}; see {log_path}"
    return body, None


def backend_of(body):
    live = [name for name, banner in BANNERS.items() if banner in body]
    if len(live) != 1:
        return None, live
    return live[0], live


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    config = root / "Engine/Saved/Config/Runtime.json"
    original = read_config(config)
    cases = [
        ("opengl-requested", "OpenGL", "OpenGL", True),
        ("vulkan-requested", "Vulkan", "Vulkan", False),
        ("impossible-request", "direct3d12", DEFAULT_BACKEND, False),
        ("nothing-requested", None, DEFAULT_BACKEND, False),
    ]
    failures = []
    rows = []
    try:
        for name, stored, expected, expect_note in cases:
            write_requested(config, stored)
            body, error = launch(root, out, name)
            if error is not None:
                failures.append(f"{name}: {error}")
                rows.append((name, stored, "LAUNCH FAILED", expected))
                continue
            actual, live = backend_of(body)
            problems = []
            if actual != expected:
                problems.append(f"came up on {live or 'no backend'}, expected {expected}")
            if stored is not None and expected != DEFAULT_BACKEND and "persisted backend request" not in body:
                problems.append("no 'persisted backend request' line, so the request did not travel")
            if stored == "direct3d12" and "unusable here" not in body:
                problems.append("an unusable stored backend did not warn")
            if problems:
                failures.append(f"{name}: " + "; ".join(problems))
            rows.append((name, stored, actual or f"?{live}", expected))
    finally:
        if original is None:
            config.unlink(missing_ok=True)
        else:
            config.write_text(original, encoding="utf-8")

    print(f"{'case':20s} {'stored':12s} {'came up on':12s} expected")
    for name, stored, actual, expected in rows:
        mark = "ok " if actual == expected else "FAIL"
        print(f"{mark} {name:18s} {str(stored):12s} {actual:12s} {expected}")

    if failures:
        print("\nfailures:")
        for failure in failures:
            print(f"  - {failure}")
        return 1
    print("\nbackend switch contract holds: the persisted request decides the next launch")
    return 0


if __name__ == "__main__":
    sys.exit(main())
