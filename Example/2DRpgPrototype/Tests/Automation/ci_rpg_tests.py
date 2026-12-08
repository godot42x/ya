#!/usr/bin/env python3
"""RPG prototype end-to-end suite: drives the real game through the automation
control plane and asserts what the player would see.

    Example/2DRpgPrototype/Tests/Automation/ci_rpg_tests.py [group ...]        (default: all)
    Example/2DRpgPrototype/Tests/Automation/ci_rpg_tests.py --list | --notify-test

Groups map to what they cover, and to what they NEED:
  validation  static: driver/evidence unit regressions, documents, locale, script stubs.
              No window, no GPU, no engine process -- it is a gate (see below).
  input       Batch 2 -- a panel owns input while it is up, and the bag/equipment
  time        Batch 3 -- the return beat runs on real time, and the keyboard main flow
  battle      Batch 1/4 -- equipment locked in battle, combat, mouse, loop, loot
  world       scenes, entities, quests, party, property overrides

The four windowed groups launch a real game: a desktop session and a GPU are prerequisites.
Pass --no-notices when something non-interactive drives them (a gate, CI), because a system
notification is for a human in front of the machine.

Desktop notices: a system notification goes out before and after every test that
moves the real OS pointer (settings_locale, dialogue_page, battle_mouse) and says
whether you may keep working; a pure window test is announced once at start.
YA_DESKTOP_NOTICE=0 silences the popups, --notify-test checks the channel.

Environment: RPG_TEST_TIMEOUT (seconds), RPG_SKIP_BUILD=1 (trust current binaries;
prints a warning), YA_DESKTOP_NOTICE=0 (terminal notices only).

Each test boots its own instance and quits it, so the suite is serial by
construction: they share one project, one build tree and one saved log dir.

The WINDOWED groups are not wired into ./ya ci on purpose. That matrix is the
profile x linkage build matrix and runs headless; these tests launch a windowed
Vulkan game and need a display/GPU session.

The validation group is the opposite: it is static, so ./ya lint and the ci gates
cell run it (through Script/ya_tools/checks.py). Run the windowed groups
explicitly, or from a job that has a desktop.
"""

from __future__ import annotations

import os
import subprocess
import sys
import time
from pathlib import Path
from ya_tools import launch  # the one place this tooling records a child process

from ya_tools.paths import REPO_ROOT as ROOT
AUTOMATION = Path(__file__).resolve().parent
NOTICE = ROOT / "Script" / "agent" / "ya_desktop_notice.py"

# A slow board (many turns, several scene boots) is the norm; the ceiling only has
# to catch a hang, not a slow run.
TIMEOUT_SECONDS = float(os.environ.get("RPG_TEST_TIMEOUT", "600"))

POINTER_TESTS = ("settings_locale", "dialogue_page", "battle_mouse")
GROUPS = ("validation", "input", "time", "battle", "world")

#: Who owns an entry when its file is not in this checkout. Only used to make a MISSING line
#: say something actionable; it does NOT excuse the failure. A registered test whose file is
#: gone is a failure -- a suite that deletes a test and still exits 0 is worse than a red run.
ENTRY_OWNERS = {"test_save_isolation": "the C0 save-isolation line"}

TESTS: list[tuple[str, str]] = [
    ("validation", "test_player_driver"),
    ("validation", "test_driver_invariants"),
    ("validation", "test_ui_documents"),
    ("validation", "test_locale_text"),
    ("validation", "test_script_stubs"),
    ("validation", "test_selftest_results"),
    # C0 (save isolation) owns this one: the fixture and its regression travel together. While
    # the file is absent from a checkout this entry fails with a MISSING line that names C0 --
    # absent is a real state to fix, not a reason to skip.
    ("validation", "test_save_isolation"),
    ("input", "inventory_modal"),
    ("input", "hud_states"),
    ("input", "inventory"),
    ("input", "settings_locale"),
    ("input", "dialogue_page"),
    ("time", "battle_return_beat"),
    ("time", "kbd_main_flow"),
    ("time", "transition_gate"),
    ("time", "fade_overlay"),
    ("battle", "battle_equipment_lock"),
    ("battle", "battle_combat"),
    ("battle", "battle_mouse"),
    ("battle", "battle_second"),
    ("battle", "equipment_loot"),
    ("battle", "equipment"),
    ("battle", "battle_turns"),
    ("battle", "battle_ai"),
    ("battle", "battle_skill_kill"),
    ("battle", "boss_beats"),
    ("world", "message_log"),
    ("world", "title_screen"),
    ("world", "camp_hub"),
    ("world", "scene_load_ticks"),
    ("world", "property_override"),
    ("world", "quest_selftest"),
    ("world", "battle_rules_selftest"),
    ("world", "quest_advance"),
    ("world", "campaign_run"),
    ("world", "party_growth"),
    ("world", "companion_selftest"),
    ("world", "companion"),
    ("world", "walk_one_cell"),
    ("world", "blocked_by_wall"),
    ("world", "quest"),
    ("world", "playthrough"),
]

def warps_pointer(name: str) -> bool:
    return name in POINTER_TESTS


#: System notifications are for a human in front of the machine. A gate has nobody there,
#: so it turns them off instead of popping windows on a build host.
NOTICES_ENABLED = True


def notice(*messages: str) -> None:
    """Best effort: the suite must not fail because a popup could not be shown."""
    if not NOTICES_ENABLED:
        return
    try:
        launch.run([sys.executable, str(NOTICE), *messages], check=False)
    except OSError:
        pass


def usage() -> str:
    """The module docstring -- what --help prints."""
    return (__doc__ or "").strip()


#: What each group needs from the machine. --list prints it, because "can I run this here"
#: is the first question, and the answer is not the same for the five groups.
GROUP_PREREQUISITES = {
    "validation": "static: no window, no GPU (a ci/lint gate)",
    "input": "window + GPU",
    "time": "window + GPU",
    "battle": "window + GPU",
    "world": "window + GPU",
}


def list_tests() -> int:
    print("groups:")
    for group in GROUPS:
        print(f"  {group:<10} {GROUP_PREREQUISITES[group]}")
    print("tests:")
    for group, name in TESTS:
        marker = "  (moves the system pointer)" if warps_pointer(name) else ""
        print(f"  {group:<10} {name}{marker}")
    return 0


def parse_args(argv: list[str]):
    """Returns (selected groups, notify-test flag, early exit code)."""
    global NOTICES_ENABLED
    selected: list[str] = []
    notify_test = False
    for arg in argv:
        if arg in ("-h", "--help"):
            print(usage())
            return [], False, 0
        if arg == "--list":
            return [], False, list_tests()
        if arg == "--notify-test":
            notify_test = True
            continue
        if arg == "--no-notices":
            # Non-interactive callers (./ya lint, the ci gates cell) must not raise popups.
            NOTICES_ENABLED = False
            continue
        if arg in GROUPS:
            selected.append(arg)
            continue
        print(f"unknown group {arg!r} (expected {'|'.join(GROUPS)})", file=sys.stderr)
        return [], False, 2
    return selected, notify_test, None


def run_test(name: str):
    """Returns (exit status, elapsed seconds)."""
    script = AUTOMATION / f"{name}.py"
    if not script.is_file():
        owner = ENTRY_OWNERS.get(name)
        print(f"  MISSING: {script}" + (f" (registered for {owner})" if owner else ""), file=sys.stderr)
        return 1, 0.0
    started = time.time()
    try:
        status = launch.run([sys.executable, str(script)], timeout=TIMEOUT_SECONDS).returncode
    except subprocess.TimeoutExpired:
        status = 124
    return status, time.time() - started


def main(argv: list[str]) -> int:
    selected, notify_test, early = parse_args(argv)
    if early is not None:
        return early

    if notify_test:
        notice("YA 通知检查",
               "这条来自 RPG 测试套件；窗口/指针测试会这样提醒你能否继续工作。",
               "现在可以继续工作")
        return 0

    if not AUTOMATION.is_dir():
        print(f"no automation directory: {AUTOMATION}", file=sys.stderr)
        return 1

    def selected_group(group: str) -> bool:
        return not selected or group in selected

    if any(selected_group(g) for g in ("input", "time", "battle", "world")):
        if os.environ.get("RPG_SKIP_BUILD") == "1":
            print("build preflight SKIPPED (RPG_SKIP_BUILD=1): the binaries may be stale",
                  file=sys.stderr)
        else:
            # The checkout ships both wrappers; `ya` is a shell script and cannot be started
            # directly on Windows.
            launcher = ROOT / ("ya.cmd" if os.name == "nt" else "ya")
            build = launch.run([str(launcher), "build", "2DRpgPrototype"])
            if build.returncode != 0:
                print("RPG build preflight FAILED", file=sys.stderr)
                return 1

    pointer_total = sum(1 for group, name in TESTS
                        if selected_group(group) and warps_pointer(name))

    # The pointer tests are the only ones that need the machine to itself. Say so up
    # front so a long keyboard sweep can run while the user keeps working.
    exclusive = False
    if pointer_total > 0:
        notice("YA 测试开始",
               f"有 {pointer_total} 个用例会移动系统指针；轮到它们时我再提醒。"
               "其余用例仍会开窗口、可能短暂抢焦点，但你可以继续工作。",
               "先构建并跑其余用例")
    else:
        notice("YA 测试开始",
               "不会移动系统指针；用例会开窗口、可能短暂抢焦点，你可以继续工作。",
               "只跑窗口用例")

    results: list[str] = []
    failed = 0
    skipped = 0
    interrupted = False
    try:
        print(f"RPG e2e suite (groups: {' '.join(selected) or 'all'})")
        for group, name in TESTS:
            if not selected_group(group):
                skipped += 1
                continue
            print()
            print(f"== [{group}] {name} ==")
            if warps_pointer(name):
                exclusive = True
                notice("请勿操作鼠标/键盘", f"正在跑 {name}：会移动系统指针。", "结束会再通知")
            status, elapsed = run_test(name)
            if status == 0:
                results.append(f"PASS  {elapsed:.0f}s  {name}")
            elif status == 124:
                results.append(f"TIMEOUT({TIMEOUT_SECONDS:.0f}s)  {name}")
                failed += 1
            else:
                results.append(f"FAIL({status})  {elapsed:.0f}s  {name}")
                failed += 1
            if warps_pointer(name):
                exclusive = False
                notice(f"{name} 完成", "可以继续操作鼠标/键盘了。", time.strftime("%H:%M:%S"))
    except KeyboardInterrupt:
        interrupted = True
    finally:
        # The shell version put this in an EXIT trap for the same reason: a pointer
        # test that still owns the mouse from the user point of view must always be
        # released, including on Ctrl-C or an exception.
        if exclusive:
            notice("YA 测试已停止", "现在可以操作鼠标/键盘了。", "退出码 130")

    print()
    print("== summary ==")
    for line in results:
        print(f"  {line}")
    print(f"  ({len(results)} ran, {skipped} not selected, {failed} failed)")

    if interrupted:
        return 130
    if failed == 0:
        notice("YA 测试全部结束",
               f"{len(results)} 个用例运行完成，没有失败。可以继续工作。", "全部结束")
    else:
        notice(f"YA 测试结束：{failed} 项失败",
               f"{len(results)} 个用例运行完成。可以继续工作，失败项见终端汇总。", "全部结束")

    if failed != 0:
        print("RPG e2e suite FAILED")
        return 1
    print("Coverage gaps: excluded legacy movement/AI/skill drivers; no full visual, audio, "
          "save/load or packaged-game acceptance.")
    print("RPG selected suite OK (not full project acceptance)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
