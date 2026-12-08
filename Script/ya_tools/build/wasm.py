"""The Emscripten toolchain and XMake's configure state, as the PRODUCT path needs them.

Both used to live inside verification scripts: the shipped web package imported
`Engine/Test/Integration/wasm/web_frame_check.py` for `snapshot_state`/`restore_state`/the toolchain, and that
script borrowed the interpreter selection from `compile_probe.py`. The mechanism was right -- one
implementation, no second truth about how the checkout is put back -- but it was owned by a
consumer. Trimming or moving a verifier could break `./ya package --platform web`, which is a
shipped product path.

So the mechanism lives here, in the build package, and the verifiers import it like the CLI does.
What stays in each consumer is what is genuinely verifier-specific: the browser harness, the
Chrome lookup, the exit-code taxonomy, the per-constant probes.

The configure state itself is not re-described here: `.xmake/**` is what xmake loads and the
compile database beside it is the derived artefact the wasm gate refuses when it is wasm-shaped.
Copying those bytes is a BACKUP of the authority, not a model of it -- there is no option list
here that could drift from xmake's own names.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from . import workspace
from ya_tools import launch  # the one place this tooling records a child process

# em++ refuses to run under an interpreter older than this, and Xcode's python3 is 3.9.
MIN_TOOLCHAIN_PYTHON = (3, 10)
TOOLCHAIN_PYTHON_ENV = "YA_TOOLCHAIN_PYTHON"
MIN_NODE = 22

# The product configure the wasm line records its numbers under. -c first, so the result is a
# function of these flags and the tree rather than of whatever the lane was configured with before.
CONFIGURE_ARGS = [
    "-c", "-p", "wasm", "-a", "wasm32",
    "--ya_profile=engine",
    "--ya_target_type=game",
    "--ya_import=off",
    "--ya_texture_transcode=off",
    "--ya_linkage=monolith",
    "-y",
]

XMAKE_STATE = ".xmake"
COMPILE_DB = "compile_commands.json"


class ToolchainError(RuntimeError):
    """The wasm toolchain is not usable on this machine. Environment, not a finding."""


class ConfigureRestoreError(RuntimeError):
    """The checkout could not be put back. Infrastructure, and never a passing run."""


def emsdk(*, checkout: Path | None = None) -> Path:
    """The installed Emscripten SDK: $EMSDK first, then the checkout's sibling directory."""
    candidates: list[Path] = []
    if value := os.environ.get("EMSDK"):
        candidates.append(Path(value))
    candidates.append((checkout or workspace.CHECKOUT).parent / "emsdk")
    for candidate in candidates:
        if _emscripten_tool(candidate, "em++") is not None:
            return candidate
    raise ToolchainError("emsdk not found: set EMSDK or install it at "
                         + str((checkout or workspace.CHECKOUT).parent / "emsdk"))


def _emscripten_tool(candidate: Path, name: str) -> Path | None:
    """The host spelling of an emsdk tool. Older Windows installs ship .bat/.cmd wrappers.

    A bare `.py` is not a candidate: CreateProcess does not consult file associations, so a
    caller handing that path to a child would fail. emsdk ships a native wrapper beside it.
    """
    directory = candidate / "upstream" / "emscripten"
    suffixes = ("", ".exe", ".bat", ".cmd") if os.name == "nt" else ("",)
    for suffix in suffixes:
        path = directory / (name + suffix)
        if path.is_file():
            return path
    return None


def emscripten_tool(name: str, *, checkout: Path | None = None) -> Path:
    """An emsdk executable in the spelling this host actually installed."""
    root = emsdk(checkout=checkout)
    tool = _emscripten_tool(root, name)
    if tool is None:
        raise ToolchainError("emsdk has no " + name + " under " + str(root / "upstream" / "emscripten"))
    return tool


def node() -> Path:
    """The Node the browser harness drives CDP with: >= 22 for the global WebSocket."""
    found = shutil.which("node")
    if found is None:
        raise ToolchainError("node not found on PATH: the browser harness is zero-dependency "
                             "but it needs node >= " + str(MIN_NODE))
    result = launch.probe([found, "--version"], capture_output=True, text=True)
    match = re.match(r"v(\d+)", result.stdout.strip())
    if not match or int(match.group(1)) < MIN_NODE:
        raise ToolchainError("node " + result.stdout.strip() + " is too old: the harness needs >= "
                             + str(MIN_NODE) + " (global WebSocket)")
    return Path(found)


def python_major_minor(candidate: str | Path) -> tuple[int, int] | None:
    """The version a candidate interpreter reports, or None when it cannot run at all."""
    try:
        result = launch.probe(
            [str(candidate), "-c", "import sys; print('%d.%d' % tuple(sys.version_info[:2]))"],
            capture_output=True, text=True, timeout=20,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if result.returncode != 0:
        return None
    try:
        major, minor = result.stdout.strip().split(".", 1)
        return int(major), int(minor)
    except ValueError:
        return None


def toolchain_python_candidates(executable: str | None = None) -> list[tuple[str, str]]:
    """(path, how it was found), in the order this project trusts them.

    Three sources, and PATH is NOT one of them. (1) The explicit override. (2) The interpreter
    running this script -- the only one whose version is known before probing, and the one `uv run`
    already chose. (3) uv's own store, read by path so a caller with PATH=/usr/bin:/bin still gets a
    3.12. Guessing from PATH is what this project removed everywhere else: there `python3` is Xcode's
    3.9 on macOS and whatever keg a Homebrew install left on Linux, so a toolchain that picks one
    silently reports a version nobody chose. No candidate means an ENVIRONMENT answer, not a guess.

    `executable` exists so a test can ask the question for an interpreter this process is not
    running under; production callers pass nothing.
    """
    candidates: list[tuple[str, str]] = []
    if override := os.environ.get(TOOLCHAIN_PYTHON_ENV):
        candidates.append((override, "$" + TOOLCHAIN_PYTHON_ENV))
    running = executable or sys.executable
    if executable is None:
        qualifies = sys.version_info >= MIN_TOOLCHAIN_PYTHON
    else:
        probed = python_major_minor(executable)
        qualifies = probed is not None and probed >= MIN_TOOLCHAIN_PYTHON
    if qualifies:
        candidates.append((running, "the interpreter running this script"))
    if uv := shutil.which("uv"):
        result = launch.probe([uv, "python", "find", "3.12"], capture_output=True, text=True)
        found = result.stdout.strip() if result.returncode == 0 else ""
        if found:
            candidates.append((found, "uv python find 3.12"))
    store = Path(os.environ.get("UV_PYTHON_INSTALL_DIR")
                 or Path.home() / ".local" / "share" / "uv" / "python")
    for entry in sorted(store.glob("cpython-*/bin/python3*"), reverse=True):
        candidates.append((str(entry), "the uv python store"))
    unique: list[tuple[str, str]] = []
    seen: set[str] = set()
    for path, how in candidates:
        key = os.path.realpath(path)
        if key not in seen:
            seen.add(key)
            unique.append((path, how))
    return unique


def toolchain_python() -> tuple[Path, str]:
    """The interpreter to hand em++, or an explanation of every candidate that was rejected."""
    wanted = ".".join(str(part) for part in MIN_TOOLCHAIN_PYTHON)
    rejected: list[str] = []
    for candidate, how in toolchain_python_candidates():
        version = python_major_minor(candidate)
        if version is None:
            rejected.append(candidate + " (did not run)")
            continue
        if version >= MIN_TOOLCHAIN_PYTHON:
            return Path(candidate), how
        rejected.append(f"{candidate} ({version[0]}.{version[1]})")
    detail = "; ".join(rejected) if rejected else "nothing runnable"
    raise ToolchainError(f"no python {wanted}+ interpreter for emscripten: em++ refuses older "
                         f"ones, and this checkout does not guess one off PATH (there `python3` is "
                         f"Xcode's 3.9 / a Homebrew keg).\n  tried: {detail}\n"
                         f"  fix: uv python install {wanted} (or point {TOOLCHAIN_PYTHON_ENV} at an "
                         f"interpreter >= {wanted})")


def environment(base: dict[str, str] | None = None, *, checkout: Path | None = None,
                require_node: bool = False) -> dict[str, str]:
    """The child environment every emsdk call needs.

    EMSDK_PYTHON is what the generated emcc/em++ wrappers read first; when it is unset they fall
    back to `command -v python3`, and so do emsdk's own shell helpers. Putting the same
    interpreter's directory first on PATH makes both resolutions agree, so a build does not depend
    on what the caller's PATH happened to contain.

    require_node is for the callers that go on to DRIVE A BROWSER (the frame check, `./ya run
    --platform web`). A C++ compile does not need node, so a probe asks for the toolchain only.
    """
    root = emsdk(checkout=checkout)
    python, _how = toolchain_python()
    env = dict(os.environ if base is None else base)
    env["EMSDK"] = str(root)
    env["EMSDK_PYTHON"] = str(python)
    if require_node:
        node()
    prefix = [str(root / "upstream" / "emscripten"), str(python.parent)]
    existing = env.get("PATH", "")
    env["PATH"] = os.pathsep.join([*prefix, existing] if existing else prefix)
    return env


def emcc(env: dict[str, str]) -> Path:
    tool = _emscripten_tool(Path(env["EMSDK"]), "emcc")
    if tool is None:
        raise ToolchainError("emsdk has no emcc under " + str(Path(env["EMSDK"]) / "upstream" / "emscripten"))
    return tool


def version(env: dict[str, str]) -> str:
    """The first line of `emcc --version`, which names the toolchain counts are comparable within."""
    result = launch.probe([str(emcc(env)), "--version"], capture_output=True, text=True, env=env)
    text = (result.stdout or "") + (result.stderr or "")
    return text.strip().splitlines()[0].strip() if text.strip() else ""


def state_paths(checkout: Path | None = None) -> tuple[Path, Path]:
    root = checkout or workspace.CHECKOUT
    return root / XMAKE_STATE, root / COMPILE_DB


class ConfigureState:
    """XMake state, compile database and derived debugger environment, byte for byte.

    `capture()` is a backup; `restore()` puts it back and PROVES it took. Never partially and never
    silently: the caller must not report a pass while the checkout is still configured for wasm,
    which is why the comparison re-reads the tree instead of trusting the writes.
    """

    def __init__(self, checkout: Path | None = None) -> None:
        self.root = (checkout or workspace.CHECKOUT).resolve()
        self.xmake_state, self.compile_db = state_paths(self.root)
        self.debug_env = self.root / "Engine/Saved/vulkan-debug.env"

    def capture(self) -> dict[str, bytes]:
        state: dict[str, bytes] = {}
        for path in sorted(self.xmake_state.rglob("*")):
            if path.is_file():
                state[path.relative_to(self.root).as_posix()] = path.read_bytes()
        for path in (self.compile_db, self.debug_env):
            if path.is_file():
                state[path.relative_to(self.root).as_posix()] = path.read_bytes()
        return state

    def restore(self, state: dict[str, bytes]) -> None:
        try:
            if self.xmake_state.exists():
                shutil.rmtree(self.xmake_state)
            for path in (self.compile_db, self.debug_env):
                path.unlink(missing_ok=True)
            for relative, content in state.items():
                path = self.root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(content)
        except OSError as error:
            raise ConfigureRestoreError("could not put the configure back: " + str(error)) from error
        current = self.capture()
        if current != state:
            missing = sorted(set(state) - set(current))[:3]
            extra = sorted(set(current) - set(state))[:3]
            changed = sorted(name for name in set(state) & set(current)
                             if state[name] != current[name])[:3]
            raise ConfigureRestoreError(
                "the configure was NOT restored (missing " + str(missing) + ", extra "
                + str(extra) + ", changed " + str(changed)
                + "): the checkout is left on the wasm configure")
