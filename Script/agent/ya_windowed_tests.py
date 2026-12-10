#!/usr/bin/env python3
"""Real-OS-window test sweeps, split by what a gate needs from the desktop.

Two windowed groups exist because "needs a window" and "needs the desktop to service that
window" are different requirements:

    test-windowed          a window must exist; creating, resizing and destroying it is local.
                           Safe to run unattended (it still bounces the dock, hence the notice).
    test-windowed-present  the compositor must actually scan out and the window manager must
                           deliver geometry events: acquire/submit/present loops, resize and
                           minimize transitions. A present on a window the compositor is not
                           servicing blocks in vkQueuePresentKHR, so this gate needs an
                           attended desktop and is never part of the routine sweep.

Environment:
    YA_DESKTOP_NOTICE=0   keep the terminal lines, skip the popup
"""
from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process

ROOT = Path(__file__).resolve().parents[2]
NOTICE = Path(__file__).resolve().with_name("ya_desktop_notice.py")

GROUPS = {
    "windowed": {
        "title": "YA 窗口测试开始",
        "message": "会创建真实窗口并可能抢焦点，但不会移动鼠标；可以继续工作。",
        "done": "YA 窗口测试结束",
        "xmake_group": "test-windowed",
        "target": "ya-windowed-test",
    },
    "present": {
        "title": "YA 呈现测试开始",
        "message": "会真的上屏并做最小化/还原转换，需要桌面在场（别锁屏、别切走），大约一分钟。",
        "done": "YA 呈现测试结束",
        "xmake_group": "test-windowed-present",
        "target": "ya-windowed-present-test",
    },
}


def commands_for(group: str) -> tuple[list[str], list[str]]:
    # xmake -g takes the GROUP name declared by set_group in Engine/Test/Test.xmake.lua,
    # which is "test-windowed" / "test-windowed-present"; the short --group names here
    # are the runner's own. The run step names the TARGET: "xmake r -g" builds every
    # default target first, so an unrelated broken target would take the gate down.
    text = GROUPS[group]
    return ["xmake", "b", "-g", text["xmake_group"]], ["xmake", "r", text["target"]]


def notice(title: str, message: str, subtitle: str = "") -> None:
    args = [sys.executable, str(NOTICE), title, message]
    if subtitle:
        args.append(subtitle)
    launch.run(args, cwd=str(ROOT))


def run_group(group: str, dry_run: bool = False, fail_on_skip: bool = False) -> int:
    text = GROUPS[group]
    if dry_run:
        for command in commands_for(group):
            print(" ".join(command))
        if fail_on_skip:
            print("# --fail-on-skip: run output will be captured and any [ SKIPPED ] fails the gate")
        return 0
    notice(text["title"], text["message"], "结束会再通知")
    try:
        for command in commands_for(group):
            skipped: list[str] = []
            if fail_on_skip and command[:2] == ["xmake", "r"]:
                completed = launch.probe(command, cwd=str(ROOT))
                output    = completed.stdout or ""
                sys.stdout.write(output)
                sys.stderr.write(completed.stderr or "")
                plain = re.sub(r"\x1b\[[0-9;]*m", "", output)
                skipped = [
                    line.strip()
                    for line in plain.splitlines()
                    if re.match(r"^\[  SKIPPED \] \S+\.\S+ \(\d+ ms\)$", line.strip())
                ]
                code = 1 if completed.returncode == 0 and skipped else completed.returncode
            else:
                code = launch.run(command, cwd=str(ROOT)).returncode
            if code != 0:
                if skipped:
                    print(
                        f"windowed gate: {len(skipped)} skipped test(s) are a failure with --fail-on-skip",
                        file=sys.stderr,
                    )
                    for line in skipped:
                        print(f"  {line}", file=sys.stderr)
                notice(text["done"] + "（有失败）", "已经结束，可以继续工作。", f"退出码 {code}")
                return code
    except Exception:
        notice(text["done"] + "（有失败）", "已经结束，可以继续工作。", "运行异常")
        raise
    notice(text["done"], "全部通过，可以继续工作。", "退出码 0")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--group", choices=["windowed", "present", "all"], default="windowed")
    parser.add_argument("--fail-on-skip", action="store_true",
                        help="treat any skipped test as a failure (a windowed gate must actually run)")
    parser.add_argument("--dry-run", action="store_true", help="print the xmake commands and exit")
    args = parser.parse_args(argv)

    groups = ["windowed", "present"] if args.group == "all" else [args.group]
    if args.dry_run:
        return max(run_group(group, dry_run=True, fail_on_skip=args.fail_on_skip) for group in groups)

    if os.environ.get("YA_DESKTOP_LOCK_HELD") != "1":
        # These suites grab the real desktop, so they take the GLOBAL desktop lock. The build lock
        # is per checkout and would not serialize two worktrees that both want the screen.
        lock = ROOT / "Script" / "agent" / "ya_lock.py"
        inner = [sys.executable, str(Path(__file__).resolve()), "--group", args.group]
        if args.fail_on_skip:
            inner.append("--fail-on-skip")
        return launch.run(
            [sys.executable, str(lock), "--kind", "desktop", "run", "--", *inner],
            cwd=str(ROOT),
        ).returncode

    for group in groups:
        code = run_group(group, fail_on_skip=args.fail_on_skip)
        if code != 0:
            return code
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
