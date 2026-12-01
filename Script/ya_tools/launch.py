"""The one place this checkout's tooling starts a child process, so the one place it is recorded.

Every script under Script/ that runs something else goes through here instead of touching
subprocess directly, and every launch prints its command line to stderr before it starts. The
line names the Python source that emitted it (base name only), so a surprising command points at
its own call site:

    [ya] launch.py:64 git submodule update --init Engine/Plugins/log.cc

Nested launches carry the same marker, which is the point: ./ya cfg runs three setup
scripts, and their own git/curl steps show up in the same stream, in order, without any of
them having to know who called it.

The record goes to stderr, never stdout. stdout is the payload -- ./ya cfg --show prints a
report, ./ya asset inspect --format json prints a document -- and piping either into a
reader must not depend on whether this module spoke.

Why here and not in each command body: the CLI used to print from its own call sites, and
./ya cfg announced nothing at all (three setup scripts and four xmake invocations ran
invisibly). A rule attached to one call site drifts; a rule attached to the launcher is a
property of the tooling.

The functions are drop-ins for the subprocess calls they replace: every keyword argument
passes through untouched (check, capture_output, text, input, timeout, env, cwd, ...), so
converting a call site cannot change its behaviour by accident -- only add the record.
"""

from __future__ import annotations

import os
import shlex
import subprocess
import sys
from pathlib import Path
from typing import Sequence

from .log import log
from .paths import REPO_ROOT


def line(cmd: Sequence[str], cwd: Path | str | None = None) -> str:
    """The argv as one retypeable line, carrying its directory when that is not this checkout."""
    text = " ".join(shlex.quote(str(part)) for part in cmd)
    if cwd is None or Path(cwd) == REPO_ROOT:
        return text
    return f"cd {shlex.quote(str(cwd))} && {text}"


#: A gate that runs while a person is committing must not print the command line of every
#: subprocess: the noise buries the one line that matters ("nothing new is red") and makes a
#: nine-second wait look like a malfunction. Interactive runs keep it -- a slow step has to
#: name its own command -- so the switch is explicit rather than a global default.
_ANNOUNCING = True


def set_announce(enabled: bool) -> None:
    global _ANNOUNCING
    _ANNOUNCING = enabled


def announce(cmd: Sequence[str], cwd: Path | str | None = None) -> str:
    """Say what is about to run, before it runs: a slow step or a hang must name its own command."""
    text = line(cmd, cwd)
    if _ANNOUNCING:
        log("ya", text, file=sys.stderr, flush=True)
    return text


def report_exit(text: str, returncode: int) -> None:
    """The last word on a failed command, after the child has already said why."""
    log("ya", f"exit {returncode}: {text}", file=sys.stderr, flush=True)


def _desktop_environment(options: dict) -> dict:
    """Hand the child the platform's own video driver.

    On macOS a shell that exported XQuartz's DISPLAY makes SDL choose the X11 driver, which
    cannot create a window on this machine: the binary then dies in createMainWindow before it
    renders anything. Only the launcher can fix this for every entry point, because the driver
    is chosen inside SDL's own load-time initialisation, before any engine code runs.
    """
    if sys.platform != "darwin":
        return options
    environment = dict(options.get("env") or os.environ)
    environment["SDL_VIDEODRIVER"] = "cocoa"
    environment.pop("DISPLAY", None)
    options["env"] = environment
    return options


def run(cmd: Sequence[str], **options) -> subprocess.CompletedProcess:
    """subprocess.run, with the command recorded first."""
    argv = [str(part) for part in cmd]
    options = _desktop_environment(options)
    text = announce(argv, options.get("cwd"))
    try:
        return subprocess.run(argv, **options)
    except subprocess.CalledProcessError as error:
        report_exit(text, error.returncode)
        raise


def spawn(cmd: Sequence[str], **options) -> subprocess.Popen:
    """subprocess.Popen, with the command recorded first (a child that outlives this call)."""
    argv = [str(part) for part in cmd]
    options = _desktop_environment(options)
    announce(argv, options.get("cwd"))
    return subprocess.Popen(argv, **options)


def sample(cmd: Sequence[str], **options) -> subprocess.CompletedProcess:
    """subprocess.run for a MEASUREMENT the caller reports itself, so it is not recorded.

    A poll inside a wait loop (free memory, load average) runs every few seconds and its
    answer -- not the command that produced it -- is what a reader needs; announcing each
    sample would bury the record it belongs to. Anything that CHANGES something, or whose
    failure a person has to act on, belongs in run()/capture() instead.
    """
    options = _desktop_environment(options)
    return subprocess.run([str(part) for part in cmd], **options)


def probe(cmd: Sequence[str], **options) -> subprocess.CompletedProcess:
    """Run a child that answers a question: capture both streams, never raise, caller judges."""
    options.setdefault("text", True)
    options.setdefault("capture_output", True)
    options["check"] = False
    return run(cmd, **options)


def capture(cmd: Sequence[str], **options) -> str:
    """Run a child whose stdout IS the answer; if it fails, show what it said, then raise."""
    argv = [str(part) for part in cmd]
    completed = probe(argv, **options)
    if completed.returncode == 0:
        return completed.stdout
    # Nothing of this child reached the terminal, so its output is the message.
    sys.stderr.write(completed.stdout or "")
    sys.stderr.write(completed.stderr or "")
    report_exit(line(argv, options.get("cwd")), completed.returncode)
    raise subprocess.CalledProcessError(completed.returncode, completed.args,
                                        completed.stdout, completed.stderr)
