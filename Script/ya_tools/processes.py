"""The one place this tooling asks whether a pid is alive.

`os.kill(pid, 0)` is the POSIX idiom for "does this process exist" and it reads as
portable. On Windows it is not a probe at all: CPython maps signals 0 and 1 to
GenerateConsoleCtrlEvent(CTRL_C_EVENT / CTRL_BREAK_EVENT, pid), which broadcasts Ctrl+C /
Ctrl+Break to every process sharing the target's console. Tooling starts its children with
Popen, so the child shares OUR console, and the "probe" interrupts the caller -- a dsh turn
that ran `os.kill(child.pid, 0)` ended itself with "turn/end aborted".

Windows therefore asks the process itself: OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION),
then GetExitCodeProcess == STILL_ACTIVE. Nothing is signalled, so the probe cannot disturb
the process it asks about. POSIX keeps os.kill(pid, 0), where ProcessLookupError really
means gone and PermissionError really means alive-but-not-ours.

`checks/check_windows_console.py` fails a tracked file that spells the Windows form itself.
"""

from __future__ import annotations

import os

#: The least right that answers "is it still running".
_PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
_STILL_ACTIVE = 259
_ERROR_ACCESS_DENIED = 5
_ERROR_INVALID_PARAMETER = 87

if os.name == "nt":
    import ctypes
    from ctypes import wintypes

    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    _kernel32.OpenProcess.restype = wintypes.HANDLE
    _kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    _kernel32.GetExitCodeProcess.restype = wintypes.BOOL
    _kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    _kernel32.CloseHandle.restype = wintypes.BOOL

    def _windows_pid_alive(pid: int) -> bool:
        handle = _kernel32.OpenProcess(_PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
        if not handle:
            error = ctypes.get_last_error()
            # ACCESS_DENIED: the process exists, it is just not ours to open.
            if error == _ERROR_ACCESS_DENIED:
                return True
            # INVALID_PARAMETER: there is no such pid. Any other error is not proof of death.
            return error != _ERROR_INVALID_PARAMETER
        try:
            code = wintypes.DWORD()
            if not _kernel32.GetExitCodeProcess(handle, ctypes.byref(code)):
                return True
            return code.value == _STILL_ACTIVE
        finally:
            _kernel32.CloseHandle(handle)


def pid_alive(pid: int) -> bool:
    """Whether `pid` names a live process, without sending it anything on Windows."""
    if pid <= 0:
        return False
    if os.name == "nt":
        return _windows_pid_alive(pid)
    try:
        os.kill(pid, 0)  # windows-console-waiver: POSIX-only branch; Windows returned above
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        # An error we cannot interpret is not evidence that the process is gone. Reporting
        # "alive" can leave a stale lock behind; reporting "dead" would reclaim a live one.
        return True
    return True
