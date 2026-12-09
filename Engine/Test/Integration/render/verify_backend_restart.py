#!/usr/bin/env python3
"""Verify that a backend chosen for the NEXT launch is the backend the next launch runs.

A backend change is a restart: the device is created for the backend the host window was built
for, and nothing in a running process can retarget that window. So the contract has two halves,
and this script asserts both, because either one alone is a lie:

  recording   `set_render_api` writes ONE key (runtime.render.apiRequested) and answers
              `restart_required` with the RUNNING backend echoed back -- it never claims the
              switch already happened, and it never changes what this process renders with;
  consuming   the next launch reads that key and comes up on the backend it names. The evidence
              is the device banner the backend itself logs, plus the absence of the other
              backend's banner -- a claim about which backend came up cannot be faked by an exit
              code, and this is the only shape that proves the stored value travelled.

The reading half is what the old version of this script asserted against a design nobody had
implemented. It is implemented now, and `--selftest` keeps the checks honest: a check that can be
deleted while the gate stays green is not a check.

Requires a desktop session and a built editor (./ya control start --build); `--selftest` needs
neither.
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

_SCRIPT_DIR = Path(__file__).resolve().parents[4] / "Script"
if str(_SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(_SCRIPT_DIR))

EXIT_RED = 1
EXIT_GREEN = 0
DEFAULT_PROJECT = "Example/HelloMaterial/HelloMaterial.yaproject"
# What each backend prints once, at device creation. Both are the string that backend itself
# emits -- taken from a real run, not guessed: a banner constant that never matches turns this
# gate into "no backend found", which reads as a failure of the thing under test.
BANNERS = {"Vulkan": "Vulkan instance created successfully", "OpenGL": "OpenGLContext: GL "}
CONFIG_PATH = "Engine/Saved/Config/Runtime.json"


def judge_record(answer, running):
    """The recording half: what `set_render_api` must say and must NOT say."""
    problems = []
    status = answer.get("status")
    if status != "restart_required":
        problems.append(f"recording answered {status!r}, expected 'restart_required'")
    if answer.get("running") != running:
        problems.append(
            f"the answer says the running backend is {answer.get('running')!r}, "
            f"but this process runs {running!r}"
        )
    reason = answer.get("reason", "")
    # The wording that matters is not a keyword but the fact: this process keeps running the old
    # backend. "recorded for the next launch; this process keeps running Vulkan" says it; a bare
    # "recorded" does not, and that omission is what makes a user think it already switched.
    if "next launch" not in reason.lower() or "running" not in reason.lower():
        problems.append(
            f"the reason does not say the change applies at the next launch and that this process "
            f"keeps running the old backend: {reason!r}"
        )
    if answer.get("nextLaunch") == running:
        problems.append("the recorded backend is the running one; nothing was actually recorded")
    return problems


def judge_launch(body, expected):
    """The consuming half: the launch came up on `expected`, and not on the other backend."""
    problems = []
    live = [name for name, banner in BANNERS.items() if banner in body]
    if live != [expected]:
        problems.append(f"device banner says {live or 'no backend'}, expected [{expected}]")
    if f"startup backend: {expected}" not in body:
        problems.append(
            f"no 'startup backend: {expected}' line: the stored value did not travel into the launch"
        )
    return problems


def selftest():
    """Feed the checks fabricated failures; each must be rejected, and a good pair accepted."""
    good_record = {"status": "restart_required", "running": "Vulkan", "nextLaunch": "OpenGL",
                   "reason": "recorded for the next launch; this process keeps running Vulkan"}
    # One banner, because one device was created: a launch that reports both backends is a
    # failure case below, not the shape of success.
    good_body = ("OpenGLContext: GL 4.1 renderer='Apple M5'\n"
                 "startup backend: OpenGL (recorded for the next launch)\n")

    cases = [
        # The dangerous lie: recording claims the switch already happened.
        ("recording claimed it switched", judge_record,
         dict(good_record, status="applied"), "Vulkan"),
        # A recording that reports the wrong running backend misleads about what is on screen.
        ("recording misreported the running backend", judge_record,
         dict(good_record, running="OpenGL"), "Vulkan"),
        # "Recorded" without saying it takes a restart reads as "already in effect".
        ("recording did not mention a restart", judge_record,
         dict(good_record, reason="recorded"), "Vulkan"),
        # Recording the backend that is already running records nothing.
        ("recording the running backend", judge_record,
         dict(good_record, nextLaunch="Vulkan"), "Vulkan"),
    ]
    launch_cases = [
        # The launch ignored the stored value.
        ("launch ignored the stored backend", judge_launch,
         "Vulkan instance created successfully\nstartup backend: Vulkan (recorded for the next launch)\n",
         "OpenGL"),
        # The launch came up on the stored backend but never read it -- the value did not travel.
        ("launch never read the stored value", judge_launch,
         "OpenGLContext: GL 4.1 renderer='Apple M5'\n", "OpenGL"),
        # Both backends reported: two devices, or a banner matched by accident.
        ("launch reported both backends", judge_launch,
         "Vulkan instance created successfully\nOpenGLContext: GL 4.1\nstartup backend: OpenGL (recorded for the next launch)\n",
         "OpenGL"),
    ]

    failures = []
    for name, check, answer, running in cases:
        if not check(answer, running):
            failures.append(f"selftest: {name} was NOT rejected")
    for name, check, body, expected in launch_cases:
        if not check(body, expected):
            failures.append(f"selftest: {name} was NOT rejected")

    if judge_record(good_record, "Vulkan"):
        failures.append("selftest: a correct recording was rejected")
    if judge_launch(good_body, "OpenGL"):
        failures.append("selftest: a correct launch was rejected")

    for failure in failures:
        print(failure)
    if failures:
        print(f"selftest: {len(failures)} case(s) wrong")
        return EXIT_RED
    total = len(cases) + len(launch_cases) + 2
    print(f"selftest: {total} cases behave ({len(cases) + len(launch_cases)} fabricated failures rejected, "
          "2 correct cases accepted)")
    return EXIT_GREEN


def config_path():
    return Path(__file__).resolve().parents[4] / CONFIG_PATH


def read_stored():
    """The key as it sits on disk: the recording half is only real if it reached the file."""
    path = config_path()
    if not path.is_file():
        return None
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    return document.get("render", {}).get("apiRequested")


def restore_stored(original):
    """Put the key back the way this script found it.

    This script changes a setting the user owns, so leaving its own choice behind would make the
    next launch start on a backend nobody asked for. `None` means the key was absent and is
    removed again rather than set to a default that was never there.
    """
    path = config_path()
    if not path.is_file():
        return
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return
    render = document.get("render")
    if not isinstance(render, dict):
        return
    if original is None:
        render.pop("apiRequested", None)
    else:
        render["apiRequested"] = original
    path.write_text(json.dumps(document, indent=4) + "\n", encoding="utf-8")


def launch_and_read(root, out, name):
    """One launch, with the device banner and the startup line read out of its log."""
    log_path = out / f"{name}.log"
    command = [
        "xmake", "run", "ya-runtime",
        "--ya-project=Example/HelloMaterial/HelloMaterial.yaproject",
        "--exit-after-frame=20", "--max-lifetime-seconds=120", "--log-level=info",
    ]
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, stdout=log, stderr=subprocess.STDOUT)
        try:
            code = process.wait(timeout=180)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=15)
            return None, f"timed out; see {log_path}"
    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    if code != 0:
        return None, f"exit={code}; see {log_path}"
    return body, None


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, help="where launch logs land (live run only)")
    parser.add_argument("--project", default=DEFAULT_PROJECT)
    parser.add_argument("--selftest", action="store_true",
                        help="check the checks against fabricated answers; needs no engine")
    args = parser.parse_args()

    if args.selftest:
        return selftest()
    if args.out is None:
        parser.error("--out is required for a live run (or use --selftest)")

    from ya_tools.control import RpcError, start

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    failures = []
    target = None
    running = None
    original = read_stored()

    # 1. Recording: the RPC answers restart_required, echoes what runs, and the key lands on disk.
    with start(root / args.project, lifetime=240.0) as session:
        state = session.call("get_render_api")
        running = state["running"]
        target = "OpenGL" if running == "Vulkan" else "Vulkan"
        print(f"running backend: {running}; recording {target} for the next launch")

        answer = session.call("set_render_api", {"api": target.lower()})
        failures.extend(judge_record(answer, running))
        print("set_render_api ->", json.dumps(answer, sort_keys=True))

        if read_stored() != target.lower():
            failures.append(
                f"the file does not hold {target.lower()!r} under render.apiRequested "
                f"(it holds {read_stored()!r})"
            )
        after = session.call("get_render_api")
        if after["running"] != running:
            failures.append(
                f"recording changed the running backend: {running!r} -> {after['running']!r}"
            )

    # 2. Consuming: the next launch comes up on the recorded backend. This is the half that was
    #    never implemented before, and the only half a restart-to-switch design can be judged on.
    try:
        body, error = launch_and_read(root, out, f"next-launch-{target}")
        if error is not None:
            failures.append(f"the next launch failed: {error}")
        else:
            failures.extend(judge_launch(body, target))
    finally:
        restore_stored(original)
        print(f"restored render.apiRequested to {original!r}")

    if failures:
        print("")
        print("backend restart contract BROKEN:")
        for failure in failures:
            print(f"  - {failure}")
        return EXIT_RED
    print("")
    print(f"backend restart contract holds: {target} was recorded and the next launch came up on it")
    return EXIT_GREEN


if __name__ == "__main__":
    sys.exit(main())