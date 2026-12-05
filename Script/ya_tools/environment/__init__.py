"""The declared Python environment: one declaration, one lock, one read-only verdict.

pyproject.toml + uv.lock at the checkout root name every third-party module the Script/
tools may import, and .python-version names the interpreter that runs them. This module is
the only place that knows how to turn those declarations into a command:

  * sync() installs the locked closure (setup writes; nothing else does),
  * doctor() reports what is ready WITHOUT writing, installing or downloading,
  * python_command() runs a script with the declared interpreter and no project env
    (for tools that import nothing outside the standard library),
  * project_env_python() is the interpreter that HAS the locked closure.

Why the distinction matters: uv run inside a project syncs it, so a "check my machine"
command that shelled out to uv run could install packages as a side effect of asking a
question. The probes therefore run the .venv interpreter directly, and python_command()
keeps --no-project for stdlib-only scripts. The ./ya launcher runs uv in project mode from
the repo root, so pyproject.toml's [tool.uv] cache-dir keeps uv's cache inside the
checkout instead of $HOME.
"""

from __future__ import annotations

import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tomllib
from dataclasses import dataclass
from pathlib import Path

from ya_tools.paths import REPO_ROOT, SCRIPT_DIR  # noqa: E402  (the one path authority)
from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.log import log

PYPROJECT = REPO_ROOT / "pyproject.toml"
LOCKFILE = REPO_ROOT / "uv.lock"
PYTHON_VERSION_FILE = REPO_ROOT / ".python-version"
VENV = REPO_ROOT / ".venv"


@dataclass(frozen=True)
class Group:
    """One optional capability: the extra that carries it and the modules it must provide."""

    extra: str
    modules: tuple[str, ...]
    unlocks: str


#: Python-side capabilities an engine build does not need but a verification run does.
GROUPS: tuple[Group, ...] = (
    Group("visual", ("numpy", "PIL"), "screenshot metrics and PNG parity probes"),
)


def uv() -> str | None:
    """The uv executable, or None when this machine has never installed it.

    uv is an EXTERNAL prerequisite (it installs the interpreter this repo declares).
    Nothing here can bootstrap it: a setup that needs uv in order to install uv cannot be
    the first step on an empty machine, so the honest answer is to name the missing binary.
    """
    return shutil.which("uv")


def declared_python_version() -> str:
    """The interpreter this checkout declares, from .python-version.

    One line, no range: this is what uv resolves, so it is what every tool must RUN.
    pyproject.toml states the compatible RANGE; doctor cross-checks that the two agree.
    """
    try:
        text = PYTHON_VERSION_FILE.read_text(encoding="utf-8").strip()
    except OSError:
        return ""
    return text.splitlines()[0].strip() if text else ""


def declared_python_range() -> str:
    """requires-python from pyproject.toml, or an empty string when it cannot be read."""
    try:
        return str(tomllib.loads(PYPROJECT.read_text(encoding="utf-8"))["project"]["requires-python"])
    except (OSError, KeyError, tomllib.TOMLDecodeError):
        return ""


def python_version_matches() -> tuple[bool, str]:
    """Whether the interpreter RUNNING this code is the one the checkout declares.

    The launcher relies on .python-version to pick the interpreter. A machine whose uv
    default is another minor version would otherwise run these scripts under it, and the
    failure would surface as a syntax error deep inside some tool. Checking here turns that
    into one sentence that names both versions.
    """
    wanted = declared_python_version()
    running = f"{sys.version_info.major}.{sys.version_info.minor}"
    if not wanted:
        return True, running
    return running == wanted, f"declared {wanted}, running {running}"


def python_command(*arguments: str) -> list[str]:
    """arguments under the declared interpreter, with NO project environment.

    --no-project is what makes this read-only: uv resolves the interpreter, discovers no
    pyproject, and creates no .venv. For scripts that import only the standard library
    (the commit gate, the renderdoc summary) that is the whole requirement.
    """
    executable = uv()
    if executable is None:
        raise RuntimeError("uv is not on PATH; it is a documented prerequisite (see README)")
    command = [executable, "run", "--no-project", "--no-python-downloads"]
    version = declared_python_version()
    if version:
        command += ["--python", version]
    return [*command, "python", *arguments]


def project_env_python() -> Path:
    """The interpreter of the locked environment (./ya setup creates it)."""
    windows = platform.system() == "Windows"
    return VENV / ("Scripts/python.exe" if windows else "bin/python")


def project_env_python_command(*arguments: str) -> list[str]:
    """arguments under the locked environment, without asking uv to sync anything.

    The probes use this: a missing .venv is then a fact to report, not a reason to create
    one behind the caller's back.
    """
    return [str(project_env_python()), *arguments]


# One question, asked inside the environment itself: where does this module come from, and
# which version of its distribution is installed. "import worked" is not enough -- an editable
# install from ANOTHER checkout and a version that drifted from uv.lock both import fine, and
# both make every later result a statement about a different tree.
_ENV_QUERY = (
    "import importlib.metadata as metadata, importlib.util as util, json, sys\n"
    "module, distribution = sys.argv[1], sys.argv[2]\n"
    "spec = util.find_spec(module)\n"
    "try:\n"
    "    version = metadata.version(distribution)\n"
    "except Exception:\n"
    "    version = None\n"
    "print(json.dumps({'origin': getattr(spec, 'origin', None), 'version': version}))\n"
)


@dataclass(frozen=True)
class Installed:
    """What the locked environment actually has: where a module lives, and its pinned version."""

    module: str
    origin: Path | None
    version: str | None

    @property
    def present(self) -> bool:
        return self.origin is not None


def installed(module: str, distribution: str | None = None) -> Installed:
    """Ask the locked environment where module comes from (read-only, never installs)."""
    interpreter = project_env_python()
    if not interpreter.is_file():
        return Installed(module, None, None)
    probe = launch.probe(
        [str(interpreter), "-c", _ENV_QUERY, module, distribution or module],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if probe.returncode != 0:
        return Installed(module, None, None)
    try:
        answer = json.loads(probe.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        return Installed(module, None, None)
    origin = answer.get("origin")
    return Installed(module, Path(origin) if origin else None, answer.get("version"))


def is_this_checkout_origin(origin: Path | None) -> bool:
    """Whether an installed module came from THIS checkout's Script/ tree."""
    if origin is None:
        return False
    try:
        return origin.resolve().is_relative_to((REPO_ROOT / "Script").resolve())
    except (OSError, RuntimeError):
        return False


def module_available(module: str) -> bool:
    """Whether module is importable in the locked environment (read-only)."""
    return installed(module).present


def default_dependencies() -> list[str]:
    """The default dependency group, as declared in pyproject.toml."""
    try:
        document = tomllib.loads(PYPROJECT.read_text(encoding="utf-8"))
    except (OSError, tomllib.TOMLDecodeError):
        return []
    names: list[str] = []
    for requirement in document.get("project", {}).get("dependencies", []):
        name = re.split(r"[<>=!~\[; ]", str(requirement), maxsplit=1)[0].strip()
        if name:
            names.append(name)
    return names


def locked_versions() -> dict[str, str]:
    """package -> version from uv.lock, so a report can quote the pinned truth."""
    try:
        document = tomllib.loads(LOCKFILE.read_text(encoding="utf-8"))
    except (OSError, tomllib.TOMLDecodeError):
        return {}
    return {
        str(package["name"]): str(package.get("version", "?"))
        for package in document.get("package", [])
        if isinstance(package, dict) and "name" in package
    }


@dataclass
class Probe:
    """One named readiness question, its verdict, and what to do about a bad one."""

    name: str
    status: str
    detail: str
    fix: str = ""
    required: bool = True


def _probe_uv() -> Probe:
    executable = uv()
    if executable is None:
        return Probe("uv", "missing", "not on PATH",
                     "install it once (https://docs.astral.sh/uv/); it also installs the declared interpreter")
    version = launch.probe([executable, "--version"], capture_output=True, text=True, check=False).stdout.strip()
    return Probe("uv", "ok", version or executable)


def _probe_interpreter() -> Probe:
    wanted = declared_python_version()
    if not wanted:
        return Probe("interpreter", "missing", ".python-version is absent or empty",
                     "write the declared interpreter, e.g. 3.12, to .python-version")
    executable = uv()
    if executable is None:
        return Probe("interpreter", "missing", f"cannot resolve {wanted} without uv", "install uv first")
    found = launch.probe([executable, "python", "find", wanted], capture_output=True, text=True, check=False)
    if found.returncode != 0:
        return Probe("interpreter", "missing", f"uv has no Python {wanted} installed", f"uv python install {wanted}")
    supports = declared_python_range()
    if supports and wanted not in supports:
        return Probe("interpreter", "stale",
                     f".python-version says {wanted} but pyproject requires-python is {supports}",
                     "make the two declarations agree")
    return Probe("interpreter", "ok", f"Python {wanted} at {found.stdout.strip()}")


def _probe_declaration() -> Probe:
    missing = [path.name for path in (PYPROJECT, LOCKFILE) if not path.is_file()]
    if missing:
        return Probe("declaration", "missing", "absent: " + ", ".join(missing),
                     "restore the tracked pyproject.toml and uv.lock")
    versions = locked_versions()
    pinned = ", ".join(f"{name} {version}" for name, version in sorted(versions.items()) if version != "0.0.0")
    return Probe("declaration", "ok", f"uv.lock pins {pinned or 'no third-party package'}")


def _probe_environment() -> Probe:
    """Is the environment this checkout's, and does it match the lock?

    Three separate questions, because they fail differently: the environment may be absent, it
    may be an editable install of ANOTHER checkout (a copied .venv, a worktree whose Script path
    moved), or it may be this checkout with versions that drifted from uv.lock. All three import
    fine, so 'import worked' answers none of them.
    """
    interpreter = project_env_python()
    if not interpreter.is_file():
        return Probe("environment", "missing", f"no environment at {VENV.relative_to(REPO_ROOT)}",
                     "./ya setup (creates it from uv.lock; it is the ONLY command that installs)")
    ours = installed("ya_tools", "ya-tools")
    if not ours.present:
        return Probe("environment", "stale", "the Script/ packages are not installed",
                     "./ya setup (installs Script/ya_tools and Script/ya_cli editable)")
    if not is_this_checkout_origin(ours.origin):
        return Probe("environment", "stale",
                     f"ya_tools resolves to {ours.origin}, outside this checkout Script/",
                     "./ya setup (reinstalls the editable package from THIS checkout)")
    pins = locked_versions()
    absent = [name for name in default_dependencies() if not installed(name.replace('-', '_'), name).present]
    if absent:
        return Probe("environment", "stale", "not installed: " + ", ".join(absent),
                     "./ya setup (the environment predates the lock, or was pruned)")
    drifted = []
    for name in default_dependencies():
        if name not in pins:
            continue
        found = installed(name.replace("-", "_"), name)
        if found.version != pins[name]:
            drifted.append(f"{name} {found.version} != uv.lock {pins[name]}")
    if drifted:
        return Probe("environment", "stale", "version drift: " + "; ".join(drifted),
                     "./ya setup (uv sync --locked restores the pinned versions)")
    detail = ", ".join(f"{name} {pins.get(name, '?')}" for name in default_dependencies())
    return Probe("environment", "ok",
                 f"{VENV.relative_to(REPO_ROOT)} has {detail}; ya_tools from this checkout")


VSWHere = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe")


def _windows_compiler() -> str | None:
    """The C++ toolchain xmake will actually use, which is not the same as what is on PATH.

    The MSVC environment (cl, link, the Windows SDK variables) only exists inside a Developer
    Prompt; outside one, cl is invisible even on a machine where xmake builds fine, because
    xmake locates the toolset through vswhere itself. Probing PATH alone therefore reported a
    ready checkout as un-buildable.
    """
    for name in ("cl", "clang-cl", "clang++", "g++"):
        found = shutil.which(name)
        if found:
            return found
    if not VSWHere.is_file():
        return None
    try:
        result = launch.sample([str(VSWHere), "-latest", "-products", "*",
                                "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                "-property", "installationPath"],
                               capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None
    installation = result.stdout.strip()
    if result.returncode != 0 or not installation:
        return None
    msvc = sorted((Path(installation) / "VC" / "Tools" / "MSVC").glob("*"))
    if not msvc:
        return None
    return f"MSVC {msvc[-1].name} via {Path(installation).name}"


def _probe_targets() -> list[Probe]:
    """xmake and a C++ compiler: the build itself, not a Python question."""
    probes: list[Probe] = []
    xmake = shutil.which("xmake")
    probes.append(Probe("xmake", "ok", xmake) if xmake else
                  Probe("xmake", "missing", "not on PATH", "install XMake (https://xmake.io/)"))
    if platform.system() == "Windows":
        compiler = _windows_compiler()
        probes.append(Probe("compiler", "ok", compiler) if compiler else
                      Probe("compiler", "missing", "no Visual Studio C++ toolset and no clang/gcc",
                            "install Visual Studio Build Tools with the C++ workload"))
    else:
        candidates = ("c++", "clang++", "g++")
        compiler = next((shutil.which(name) for name in candidates if shutil.which(name)), None)
        probes.append(Probe("compiler", "ok", compiler) if compiler else
                      Probe("compiler", "missing", f"none of {', '.join(candidates)} on PATH",
                            "install the platform C++ toolchain (MSVC / clang / gcc)"))
    return probes


def _probe_vulkan_sdk() -> Probe:
    # A repo-local SDK is what the build links against, so it is the authoritative
    # answer wherever the installer can put one; VULKAN_SDK is only the fallback for a
    # host without a repo-local install (Windows machines usually ship the LunarG one).
    roots = sorted(
        path for path in (REPO_ROOT / "Engine" / "ThirdParty" / "VulkanSDK").glob("*")
        if path.is_dir() and not path.name.startswith(".")
    )
    if roots:
        detail = "repo-local " + ", ".join(path.name for path in roots)
        if len(roots) > 1:
            # Two versions side by side is how the linker and the debugger end up on
            # different headers; name both instead of silently picking one for the reader.
            detail += " (several installed: the build picks the highest, .vscode names one)"
        return Probe("vulkan", "ok", detail, required=False)
    sdk = os.environ.get("VULKAN_SDK")
    if sdk:
        return Probe("vulkan", "ok", sdk, required=False)
    installer = "./ya vulkan-sdk" if sys.platform in ("darwin", "win32") else None
    return Probe("vulkan", "missing", "no repo-local Vulkan SDK and VULKAN_SDK is unset",
                 installer or "install the Vulkan SDK", required=False)


def _probe_hook() -> Probe:
    configured = launch.probe(["git", "config", "core.hooksPath"], cwd=REPO_ROOT,
                                capture_output=True, text=True, check=False)
    if configured.returncode != 0:
        return Probe("hook", "missing", "this directory is not a git checkout", "", required=False)
    value = configured.stdout.strip()
    if value != ".githooks":
        return Probe("hook", "missing", f"core.hooksPath is {value or 'unset'}",
                     "uv run --python 3.12 --no-project python -m ya_tools.environment.install_git_hooks",
                     required=False)
    return Probe("hook", "ok", "core.hooksPath=.githooks", required=False)


def _probe_groups() -> list[Probe]:
    probes: list[Probe] = []
    for group in GROUPS:
        absent = [module for module in group.modules if not module_available(module)]
        if absent:
            probes.append(Probe(f"extra:{group.extra}", "optional",
                                f"missing {', '.join(absent)}; unlocks {group.unlocks}",
                                f"uv sync --locked --extra {group.extra}", required=False))
        else:
            probes.append(Probe(f"extra:{group.extra}", "ok", group.unlocks, required=False))
    return probes


def probe() -> list[Probe]:
    """Every readiness question, in the order a reader wants them answered."""
    probes = [_probe_uv(), _probe_interpreter(), _probe_declaration(), _probe_environment()]
    probes += _probe_targets()
    probes += [_probe_vulkan_sdk(), _probe_hook()]
    probes += _probe_groups()
    return probes


def doctor(as_json: bool = False) -> int:
    """Report readiness and change nothing. Exit 1 when something REQUIRED is not ready."""
    probes = probe()
    broken = [item for item in probes if item.required and item.status != "ok"]
    if as_json:
        print(json.dumps({"ready": not broken, "probes": [item.__dict__ for item in probes]}, indent=2))
        return 1 if broken else 0
    for item in probes:
        log("ya doctor", f"{item.status:<8} {item.name:<16} {item.detail}")
        if item.fix and item.status != "ok":
            log("ya doctor", f"{'':<8} {'':<16} -> {item.fix}")
    if broken:
        log("ya doctor", "not ready: " + ", ".join(item.name for item in broken))
    else:
        log("ya doctor", "ready: this checkout can configure, build and verify")
        optional = [item.name for item in probes if not item.required and item.status != "ok"]
        if optional:
            log("ya doctor", "optional, not installed: " + ", ".join(optional))
    return 1 if broken else 0


def sync(*, extras: bool = True) -> None:
    """Create or update the locked environment. Idempotent by construction.

    --locked refuses to resolve: when pyproject and uv.lock disagree this fails and names
    the file to update, instead of silently writing a new lock from a machine with network
    access. The second run is a no-op ("Checked N packages"), which is what makes setup
    safe to repeat.
    """
    executable = uv()
    if executable is None:
        raise SystemExit(
            "uv is not on PATH. It is the prerequisite for this checkout's Python environment\n"
            "(it also installs the interpreter that .python-version names):\n"
            "  https://docs.astral.sh/uv/"
        )
    version = declared_python_version()
    command = [executable, "sync", "--locked", "--no-progress"]
    if extras:
        command.append("--all-extras")
    if version:
        command += ["--python", version]
    log("ya setup", " ".join(command))
    launch.run(command, cwd=REPO_ROOT, check=True)
