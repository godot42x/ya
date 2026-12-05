"""Everything the commands forward to: the build service, the side tools, and the project argument.

Command bodies describe intent ("build this closure") instead of command lines; the argv, the
child-process environment and the .yaproject lookup live here. The build itself is
`ya_tools.build.service`: it owns the machine budget, the pinned project root and the proof, so
`./ya b` and `agent/ya_build.py` cannot produce two different kinds of build any more.
"""

from __future__ import annotations

import platform
import re
import subprocess
import sys
from difflib import get_close_matches
from pathlib import Path

from ya_tools.build import cache, lease, service, workspace
from ya_tools.build import targets as build_target_info
from ya_tools.launch import announce  # re-exported: commands and control record through this module

from . import SCRIPT_DIR, WORKSPACE_ROOT, fail


def is_darwin() -> bool:
    return platform.system() == "Darwin"


# Which module installs the shared Vulkan SDK on each host. One mapping so `./ya setup`,
# `./ya vulkan-sdk` and their aliases cannot disagree about which installer runs.
VULKAN_SDK_MODULES = {
    "darwin": "ya_tools.environment.setup_vulkan_sdk_macos",
    "win32": "ya_tools.environment.setup_vulkan_sdk_windows",
}


def build_subprocess_env() -> dict[str, str]:
    """The ambient environment plus the repo-local Vulkan SDK this checkout links.

    The loader search path, the ICD manifest AND the layer directory come from one selection
    (`ya_tools.build.vulkan_sdk`), added only where the caller has none. The manifest is not
    optional company for the library path: without it the loader falls back to a portability
    library that does not implement VK_KHR_surface, window creation fails, and every test that
    opens a window reports a red that says nothing about the code under test. The layer directory
    matters for the other direction: absent it, the loader prints "layer is not supported" and
    then runs WITHOUT validation -- a clean-looking run that measured nothing.
    """
    return workspace.child_env()


def run(cmd: list[str], *, cwd: Path = WORKSPACE_ROOT) -> None:
    workspace.run(cmd, cwd=cwd)


def capture(cmd: list[str]) -> str:
    return workspace.capture(cmd)


def probe(cmd: list[str], *, cwd: Path = WORKSPACE_ROOT) -> subprocess.CompletedProcess:
    """Run a query and let the caller read its exit code; nothing is raised here."""
    return workspace.capture_result(cmd, cwd=cwd)


def normalize_engine_args(engine_args: list[str]) -> list[str]:
    return engine_args[1:] if engine_args[:1] == ["--"] else engine_args


def setup_workspace() -> None:
    """Prepare the checkout: submodules, third-party directories, the repo-local Vulkan SDK.

    This is `./ya setup`, and only `./ya setup`: configuring the build (`./ya cfg`) must not
    silently install anything, because "what is missing" and "configure the build" are two
    answers a reader has to be able to tell apart. A checkout that skips this step gets xmake's
    own "packages(vulkansdk) not found" / "unknown target(utility.cc)" instead of a run that
    quietly fixes itself and later looks like it was always prepared.
    """
    run([sys.executable, "-m", "ya_tools.environment.setup_submodules"])
    run([sys.executable, "-m", "ya_tools.environment.setup_3rd_party"])
    if sys.platform in ("darwin", "win32"):
        run([sys.executable, "-m", VULKAN_SDK_MODULES[sys.platform]])


def _is_builddir_arg(arg: str) -> bool:
    return arg in ("-o", "--builddir") or arg.startswith(("--builddir=", "-o"))


def _cache_args(config_args: list[str]) -> list[str]:
    """The object-cache flags this configure must keep across `xmake f -c`.

    The cache is per checkout and its directory is xmake's own default (`<builddir>/.build_cache`),
    so the normal answer is "no flag": `ya_tools.build.cache` bounds that directory after a build.
    What still has to be repeated on both `xmake f` calls is anything the caller asked for
    explicitly -- an `--ccachedir=` would otherwise be written by the second call into a
    configuration the first call already reset -- and turning caching off for this checkout.
    """
    if any(arg in ("--ccache=n", "--ccache=no") for arg in config_args):
        return ["--ccache=n"]
    explicit = [arg for arg in config_args if arg.startswith(("--ccachedir", "--ccache="))]
    if explicit:
        return explicit
    if cache.budget_bytes() == 0:
        return ["--ccache=n"]
    return []


def apply_config(mode: str, force: bool, config_args: list[str]) -> None:
    """Configure this checkout, exclusively, and publish what the configuration decided.

    Configuring is a transaction, not one command: `xmake c` wipes the tree and the sequence
    writes one configure state. Another step reading that state in the middle would build the
    half-configured tree, so the whole sequence holds the checkout lease -- and the lease is what
    `./ya package --platform web` also holds while it puts the tree back afterwards.

    It does NOT prepare the checkout. Submodules, third-party directories and the Vulkan SDK are
    `./ya setup` (see setup_workspace above): the order is setup -> cfg, and keeping them apart is
    what lets "the tree is not prepared" fail at the step that says so.
    """
    with lease.held("cfg"):
        extra_config = list(config_args)
        if not any(_is_builddir_arg(arg) for arg in extra_config):
            # A managed worktree can inherit a build/ symlink to the primary checkout.
            # XMake's generated unity sources then resolve against that checkout and
            # mix its dirty sources into this build, so give a linked checkout a build
            # dir of its own instead.
            if (WORKSPACE_ROOT / "build").is_symlink():
                extra_config.append(f"--builddir={WORKSPACE_ROOT / ('build-' + WORKSPACE_ROOT.parent.name)}")
        builddir_args = [arg for arg in extra_config if _is_builddir_arg(arg)]
        # Flags that must SURVIVE `xmake f -c`: that call resets the configuration, so `builddir`
        # and an explicit `ccachedir` are gone unless both `xmake f` calls carry them. Carrying
        # them in one call only is how a cache directory was once set and silently dropped on the
        # next configure, leaving the budget pointing at a directory nobody filled.
        surviving = [*builddir_args, *_cache_args(extra_config)]
        rest = [arg for arg in extra_config if arg not in surviving]
        if force:
            run(["xmake", "c", *builddir_args])
        # -P last is the configure position (see workspace.pin_tail); the working directory is the
        # same checkout, so this is belt and braces -- but the two must not be able to disagree.
        run(workspace.pin_tail(["xmake", "f", "-c", "-y", *surviving]))
        run(workspace.pin_tail(["xmake", "f", "-m", mode, "-y", *surviving, *rest]))
        run(workspace.pin_tail(["xmake", "project", "-k", "compile_commands"]))
        # This is the moment the truth changed, for the debugger AND for every cached target answer.
        lease.note_configure()
        service.publish_debug_env()


def artifacts_outside_proof(name: str) -> list[tuple[str, Path]]:
    """Artifacts on disk that differ from the build proof's recorded content."""
    return build_target_info.artifacts_outside_proof(name)


def build_targets_for(project_path: Path | None, include_editor: bool) -> list[str]:
    """The targets a project needs, or the default host pair without one."""
    if project_path:
        cmd = [sys.executable, "-m", "ya_tools.package.bundle", "build-targets", "--project", str(project_path)]
        if include_editor:
            cmd.append("--editor")
        return [line.strip() for line in capture(cmd).splitlines() if line.strip()]
    return ["ya-runtime", "ya-game-editor"] if include_editor else ["ya-runtime"]


def build_targets(targets: list[str], build_args: list[str]) -> None:
    # xmake builds one target per invocation (xmake 3.0.8); service.build keeps the slot and the
    # proof per invocation, which is also the granularity the proof is written at.
    for target in targets:
        code = service.build([*build_args, target])
        if code != 0:
            raise SystemExit(code)


def runtime_binary() -> Path:
    """The built ya-runtime, resolved from the target rather than from a run command.

    `xmake r` on this fork hands the program and its arguments to execv as one string, so every
    run that passes an argument dies with `execv(<path> <args>) failed(2)` before the process
    starts -- the path exists and execs fine on its own. Resolving the target file and spawning
    it directly keeps the same binary and the same arguments, and drops only the broken step.
    """
    text = re.sub(r"\x1b\[[0-9;]*m", "", capture(["xmake", "show", "-t", "ya-runtime"]))
    match = re.search(r"targetfile:\s+([^\n]+)", text)
    if not match:
        fail("run", "cannot resolve the ya-runtime binary from `xmake show -t ya-runtime`")
    binary = (WORKSPACE_ROOT / match.group(1).strip()).resolve()
    if not binary.is_file():
        fail("run", f"ya-runtime is not built at {binary}; run `./ya build` first")
    return binary


def _option(argv: list[str], name: str) -> str | None:
    """The value of --name, written either as --name=value or --name value."""
    for index, part in enumerate(argv):
        if part.startswith(f"{name}="):
            return part.split("=", 1)[1]
        if part == name and index + 1 < len(argv):
            return argv[index + 1]
    return None


def refuse_unsupported_pipeline(argv: list[str]) -> None:
    """Name the one pipeline the compatible GL backend cannot build, instead of asserting later.

    Deferred layouts carry storage buffers; the OpenGL backend reports none, refuses the GBuffer
    pipeline and the frame resource set then dies on an assert. The refusal is correct, the crash
    is not: say so here, where the caller can still choose --pipeline forward.
    """
    if _option(argv, "--render-api") == "opengl" and _option(argv, "--pipeline") == "deferred":
        fail("run", "the OpenGL backend is forward-only (it has no storage buffers); pass --pipeline forward")


def imported_products_root() -> Path:
    """Where the import step writes its products: one tree at the workspace root, untracked."""
    return WORKSPACE_ROOT / "Derived"


def ensure_project_imported(project_path: Path | None, include_editor: bool) -> None:
    """Import once when this checkout has never been imported.

    The editor imports its project content on startup; the runtime has no import path at all, so a
    fresh checkout -- every new worktree, because Derived is not tracked -- launches into a frame
    with no textures and no prefabs. It still exits 0 and still writes a screenshot, so the black
    picture reads as a renderer fault: this cost two wrong attributions today.

    The check is one directory listing when the checkout is warm. Nothing here repairs a *stale*
    generation: a changed source still reports what it is missing and what to run.
    """
    if include_editor or project_path is None:
        return
    derived = imported_products_root()
    if derived.is_dir() and any(derived.iterdir()):
        return
    content = project_path.parent / "Content"
    if not content.is_dir() or not any(content.iterdir()):
        return
    print(
        f"{project_path.parent.name}: no imported products in this checkout; importing once "
        "(the editor does this on startup, the runtime has no import path)",
        flush=True,
    )
    run([sys.executable, "-m", "ya_cli", "asset", "import", "--all", "--project", str(project_path)])


def run_runtime(project_path: Path | None, include_editor: bool, run_args: list[str], engine_args: list[str],
                capture: bool = False):
    """Run ya-runtime and hand back the child process, so a caller can judge its exit code.

    `capture` keeps the run's output for the caller instead of streaming it: a screenshot asks what
    the run logged, and a caller that only wants the picture should not have to scrape a file the
    runtime happened to write.
    """
    refuse_unsupported_pipeline(engine_args)
    ensure_project_imported(project_path, include_editor)
    cmd = [str(runtime_binary()), *run_args]
    if project_path:
        cmd.append(f"--ya-project={project_path}")
    if include_editor:
        cmd.append("--editor")
    if capture:
        # `capture_result` keeps the output without judging the exit code: the caller decides
        # what a failed run means (a shot refuses to read a picture from it).
        return probe([*cmd, *engine_args])
    return run([*cmd, *engine_args])


def default_package_output(project_path: Path | None) -> Path:
    return WORKSPACE_ROOT / "Package" / (project_path.stem if project_path else "ya-runtime")


def _all_projects() -> list[Path]:
    """Every project descriptor in the checkout, minus collected packages."""
    return [
        path
        for path in WORKSPACE_ROOT.glob("**/*.yaproject")
        if "Engine/Saved/Package" not in path.as_posix() and not path.is_relative_to(WORKSPACE_ROOT / "Package")
    ]


def _did_you_mean(project: str) -> str:
    """The did-you-mean tail for a project nobody has, or empty when nothing is close."""
    name = Path(project).name
    wanted = name if "." in name else f"{name}.yaproject"
    projects = _all_projects()
    close = set(get_close_matches(wanted, [path.name for path in projects], n=3, cutoff=0.6))
    hits = sorted(path for path in projects if path.name in close)[:3]
    if not hits:
        return ""
    return "\n\ndid you mean:\n" + "\n".join(f"  {path.relative_to(WORKSPACE_ROOT)}" for path in hits)


def resolve_project(project: str | None, command: str) -> Path | None:
    """The project argument as a file, or None when the command can do without it.

    A bare name is the short form (`./ya re HelloMaterial`): it resolves to the one
    .yaproject that carries it, preferring the `Example/<name>/<name>.yaproject`
    layout the makefile used to spell out. Anything with a separator or a suffix is a
    path, taken relative to the checkout root.
    """
    if not project:
        return None

    if "/" not in project and "." not in project:
        matches = sorted(path for path in _all_projects() if path.name == f"{project}.yaproject")
        conventional = WORKSPACE_ROOT / "Example" / project / f"{project}.yaproject"
        if conventional in matches:
            return conventional
        if len(matches) == 1:
            return matches[0]
        if not matches:
            fail(command, f"no project named {project}{_did_you_mean(project)}")
        listing = "".join(f"\n  {path.relative_to(WORKSPACE_ROOT)}" for path in matches)
        fail(command, f"{project} matches {len(matches)} projects:{listing}")

    path = Path(project)
    if path.suffix == ".yamodule":
        fail(
            command,
            f"the project must be a .yaproject file, not a .yamodule: {project}\n\n"
            f".yamodule is a module manifest; run/package need the project descriptor."
            f"{_did_you_mean(project)}",
        )
    if path.suffix != ".yaproject":
        fail(command, f"the project must be a .yaproject file: {project}{_did_you_mean(project)}")
    resolved = (WORKSPACE_ROOT / path).resolve()
    if not resolved.is_file():
        fail(command, f"project not found: {project}{_did_you_mean(project)}")
    return resolved


def require_project(project: str | None, command: str) -> Path:
    path = resolve_project(project, command)
    if path is None:
        fail(command, f"{command} needs a project, e.g. ./ya {command} HelloMaterial")
    return path
