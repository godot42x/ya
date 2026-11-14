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
    },
    "present": {
        "title": "YA 呈现测试开始",
        "message": "会真的上屏并做最小化/还原转换，需要桌面在场（别锁屏、别切走），大约一分钟。",
        "done": "YA 呈现测试结束",
    },
}


def notice(title: str, message: str, subtitle: str = "") -> None:
    args = [sys.executable, str(NOTICE), title, message]
    if subtitle:
        args.append(subtitle)
    launch.run(args, cwd=str(ROOT))


def run_group(group: str) -> int:
    text = GROUPS[group]
    notice(text["title"], text["message"], "结束会再通知")
    try:
        for command in (["xmake", "b", "-g", group], ["xmake", "r", "-g", group]):
            code = launch.run(command, cwd=str(ROOT)).returncode
            if code != 0:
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
    args = parser.parse_args(argv)

    if os.environ.get("YA_DESKTOP_LOCK_HELD") != "1":
        # These suites grab the real desktop, so they take the GLOBAL desktop lock. The build lock
        # is per checkout and would not serialize two worktrees that both want the screen.
        lock = ROOT / "Script" / "agent" / "ya_lock.py"
        return launch.run(
            [sys.executable, str(lock), "--kind", "desktop", "run", "--", sys.executable, str(Path(__file__).resolve()),
             "--group", args.group],
            cwd=str(ROOT),
        ).returncode

    groups = ["windowed", "present"] if args.group == "all" else [args.group]
    for group in groups:
        code = run_group(group)
        if code != 0:
            return code
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
