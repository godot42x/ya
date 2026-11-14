#!/usr/bin/env python3
"""Desktop notice for tests that take over the pointer, focus, or screen.

    python3 Script/agent/ya_desktop_notice.py "<title>" "<message>" ["<subtitle>"]

The runner states whether the user may keep working. Terminal output is always
written too, because notification permission can be denied silently.

Environment:
    YA_DESKTOP_NOTICE=0       print only, never pop a system notification
    YA_DESKTOP_NOTICE_DRY=1   print and report what would be sent
    YA_DESKTOP_NOTICE_DRY=2   print the payload that would be sent (escaping check)
"""
from __future__ import annotations

import os
import shutil
import sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process


def fold(text: str) -> str:
    return text.replace("\r", " ").replace("\n", " ").strip()


def applescript_quote(text: str) -> str:
    return text.replace("\\", "\\\\").replace('"', '\\"')


def emit(title: str, message: str, subtitle: str) -> None:
    print(f"[notice] {title} -- {message}", file=sys.stderr)


def send_macos(title: str, message: str, subtitle: str) -> bool:
    script = f'display notification "{applescript_quote(message)}" with title "{applescript_quote(title)}"'
    if subtitle:
        script += f' subtitle "{applescript_quote(subtitle)}"'
    if os.environ.get("YA_DESKTOP_NOTICE_DRY") == "2":
        print(script)
        return True
    if not shutil.which("osascript"):
        return False
    return launch.run(["osascript", "-e", script], capture_output=True).returncode == 0


def send_linux(title: str, message: str, subtitle: str) -> bool:
    if os.environ.get("YA_DESKTOP_NOTICE_DRY") == "2":
        print(f"notify-send {title!r} {message!r}")
        return True
    if not shutil.which("notify-send"):
        return False
    return launch.run(["notify-send", title, message], capture_output=True).returncode == 0


def powershell_quote(text: str) -> str:
    return text.replace("'", "''")


def send_windows(title: str, message: str, subtitle: str) -> bool:
    body = message if not subtitle else f"{subtitle}: {message}"
    script = (
        "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType=WindowsRuntime] > $null;"
        "$t=[Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent("
        "[Windows.UI.Notifications.ToastTemplateType]::ToastText02);"
        "$n=$t.GetElementsByTagName('text');"
        f"$n.Item(0).AppendChild($t.CreateTextNode('{powershell_quote(title)}')) > $null;"
        f"$n.Item(1).AppendChild($t.CreateTextNode('{powershell_quote(body)}')) > $null;"
        "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier("
        "'Microsoft.Windows.PowerShell').Show([Windows.UI.Notifications.ToastNotification]::new($t))"
    )
    if os.environ.get("YA_DESKTOP_NOTICE_DRY") == "2":
        print(script)
        return True
    if not shutil.which("powershell"):
        return False
    return launch.run(
        ["powershell", "-NoProfile", "-Command", script], capture_output=True
    ).returncode == 0


def main(argv: list[str]) -> int:
    title = argv[0] if argv else "YA"
    message = argv[1] if len(argv) > 1 else ""
    subtitle = argv[2] if len(argv) > 2 else ""
    if not message:
        print(f"usage: {sys.argv[0]} <title> <message> [subtitle]", file=sys.stderr)
        return 64

    title, message, subtitle = fold(title), fold(message), fold(subtitle)
    emit(title, message, subtitle)

    if os.environ.get("YA_DESKTOP_NOTICE_DRY") == "1":
        print(f"[notice] would send: title={title} message={message} subtitle={subtitle}", file=sys.stderr)
        return 0
    if os.environ.get("YA_DESKTOP_NOTICE", "1") == "0":
        return 0

    senders = {"darwin": send_macos, "linux": send_linux, "win32": send_windows}
    sender = senders.get(sys.platform)
    if sender is not None:
        try:
            sender(title, message, subtitle)
        except OSError:
            pass
    # No notifier is not a failure: the terminal line above is the message.
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
