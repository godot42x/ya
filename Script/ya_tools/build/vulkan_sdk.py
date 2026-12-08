"""Which Vulkan SDK this checkout uses -- one answer for compiling, running and debugging.

Four places used to answer separately: `xmake/package/vulkan/xmake.lua` scanned version
directories; `ya_cli/xmake.py` put EVERY version's lib directory on DYLD_LIBRARY_PATH; the
bundle tool re-scanned for an install that ships MoltenVK; and `.vscode/launch.json` named
version 1.4.341.1 by hand -- a directory a fresh worktree does not even have, because a worktree
links only the versions the shared cache installed. A debugger pointed at a different SDK than
the binary was compiled against is the worst of those: it loads a loader/ICD pair from one
version while the process was built against another, and nothing reports the mismatch.

The authority is the CONFIGURED GRAPH: the `linkdirs` of a target that links the SDK is,
literally, the directory the build linked against. The on-disk scan exists only for a checkout
that has never been configured, and it deliberately mirrors the Lua rule (string sort over version
directory names, highest valid one wins) so the fallback cannot disagree with the next configure.
"""

from __future__ import annotations

import os
import sys
from dataclasses import dataclass
from pathlib import Path

from . import lease, targets, workspace

SDK_ROOT = "Engine/ThirdParty/VulkanSDK"
# The versioned directory each host compiles against, in the order the Lua/packaging code looks.
PLATFORM_DIRS = {"darwin": ("macOS",), "win32": ("windows",), "linux": ("linux", "x86_64")}


def include_dir_name() -> str:
    return "Include" if sys.platform == "win32" else "include"


def lib_dir_name() -> str:
    return "Lib" if sys.platform == "win32" else "lib"


@dataclass(frozen=True)
class Sdk:
    version: str
    directory: Path  # <root>/<version>/<platform>

    @property
    def lib(self) -> Path:
        return self.directory / lib_dir_name()

    @property
    def include(self) -> Path:
        return self.directory / include_dir_name()

    @property
    def icd_manifest(self) -> Path:
        return self.directory / "share" / "vulkan" / "icd.d" / "MoltenVK_icd.json"

    @property
    def layer_dir(self) -> Path:
        return self.directory / "share" / "vulkan" / "explicit_layer.d"


def platform_dirs() -> tuple[str, ...]:
    if sys.platform == "darwin":
        return PLATFORM_DIRS["darwin"]
    if sys.platform == "win32":
        return PLATFORM_DIRS["win32"]
    return PLATFORM_DIRS["linux"]


def _from_graph(checkout: Path) -> Sdk | None:
    """The SDK some target in this configuration links, if the graph names one."""
    root = (checkout / SDK_ROOT).resolve()
    for name in ("ya-runtime", "ya-engine", "ya-game-editor"):
        try:
            info = targets.query(name, checkout=checkout)
        except targets.TargetQueryError:
            continue
        for directory in (*info.linkdirs, *info.includedirs):
            try:
                relative = directory.relative_to(root)
            except ValueError:
                continue
            parts = relative.parts
            if len(parts) >= 2 and parts[1] in platform_dirs():
                # linkdirs name <version>/<platform>/lib, includedirs <version>/<platform>/include:
                # the SDK is the two-part prefix they share, not either directory itself.
                return Sdk(parts[0], root / parts[0] / parts[1])
    return None


def _from_disk(checkout: Path) -> Sdk | None:
    """Mirror of the Lua rule for a checkout with no configure: highest valid version wins."""
    root = checkout / SDK_ROOT
    if not root.is_dir():
        return None
    versions = sorted(path.name for path in root.iterdir() if path.is_dir())
    for version in reversed(versions):
        for platform in platform_dirs():
            directory = root / version / platform
            header = directory / include_dir_name() / "vulkan" / "vulkan.h"
            if header.is_file():
                return Sdk(version, directory)
    return None


# One answer per checkout per configure generation: every child process spawn asks for it, and
# the graph query behind it is a subprocess. Keyed by the generation because a process CAN
# configure (the web package does, and restores) and the linked SDK is what a configure decides.
_SELECTED: dict[tuple[Path, int], Sdk | None] = {}


def selected(*, checkout: Path | None = None, refresh: bool = False) -> Sdk | None:
    """The SDK this checkout builds and runs against, or None when there is none.

    refresh is for the one caller that runs AFTER a configure it caused: a `./ya cfg` on a fresh
    clone caches "no SDK" while setup is still installing one, and the cached answer would then be
    published to the debugger instead of the one xmake just linked.
    """
    root = (checkout or workspace.CHECKOUT).resolve()
    key = (root, lease.generation(root))
    if refresh or key not in _SELECTED:
        _SELECTED[key] = _from_graph(root) or _from_disk(root)
    return _SELECTED[key]


def child_env(base: dict[str, str] | None = None, *, checkout: Path | None = None) -> dict[str, str]:
    """The ambient environment plus the selected SDK, added only where the caller has none.

    A machine that already resolves Vulkan through its own setup keeps it: these are fallbacks for
    a checkout-relative SDK, not an opinion about the host. VK_LAYER_PATH is included because a
    loader that cannot find the manifest prints "layer is not supported" and then runs without
    validation -- a silent no-op that reads like a clean run.
    """
    env = dict(os.environ if base is None else base)
    sdk = selected(checkout=checkout)
    if sdk is None or sys.platform != "darwin":
        return env
    current = env.get("DYLD_LIBRARY_PATH", "")
    env["DYLD_LIBRARY_PATH"] = str(sdk.lib) + (":" + current if current else "")
    for key, value in (("VK_ICD_FILENAMES", sdk.icd_manifest), ("VK_LAYER_PATH", sdk.layer_dir),
                       ("VULKAN_SDK", sdk.directory)):
        env.setdefault(key, str(value))
    return env


def debug_env(*, checkout: Path | None = None) -> str:
    """The dotenv body a debugger needs to launch this checkout's binary.

    It is generated, not written by hand: the debugger is the one consumer that cannot run
    `xmake show` at launch time, so it reads the answer a configure already produced.
    """
    sdk = selected(checkout=checkout, refresh=True)
    if sdk is None or sys.platform != "darwin":
        return ""
    return "\n".join((
        "# Generated by ./ya cfg -- the Vulkan SDK this checkout builds against.",
        "# Do not edit: run ./ya cfg (or ./ya vulkan-sdk-macos) after changing the SDK.",
        "VULKAN_SDK=" + str(sdk.directory),
        "DYLD_LIBRARY_PATH=" + str(sdk.lib),
        "VK_ICD_FILENAMES=" + str(sdk.icd_manifest),
        "VK_LAYER_PATH=" + str(sdk.layer_dir),
        "",
    ))
