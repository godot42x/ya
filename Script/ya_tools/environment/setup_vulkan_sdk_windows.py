"""Install the LunarG Vulkan SDK for Windows into a shared per-user cache and
expose it to this checkout through a junction.

This is the Windows counterpart of setup_vulkan_sdk_macos.py and keeps the same
shape on purpose, so one mental model covers both hosts:

- One shared SDK copy per machine instead of one per worktree: parallel agents
  and linked worktrees reuse it.
- The checkout-local discovery contract is unchanged: xmake and the launcher
  look under Engine/ThirdParty/VulkanSDK/<version>/windows. On Windows that
  entry is a junction into the shared install root (a symlink needs developer
  mode or elevation; a junction does not).
- Installs are atomic: install into a pid-unique temp directory, validate,
  then rename into place, so concurrent agents never observe a half install.

Shared root resolution (first match wins):
1. $YA_VULKAN_SDK_ROOT -- explicit override (e.g. a team CI cache dir)
2. <main project>/Engine/ThirdParty/VulkanSDK, where the main project follows
   Script/ya_tools/environment/shared_cache.py ($YA_CACHE_ROOT / git config
   ya.cacheRoot / a worktree's common git dir). Real files stay in the main
   project; linked worktrees point back at them.

Layout produced
---------------
    <shared>/<version>/windows/                 # installed SDK root
        Bin/  Include/  Lib/  share/ ...
    <shared>/.cache/vulkansdk-windows-<version>.exe   # installer cache (retained)
    <checkout>/Engine/ThirdParty/VulkanSDK/<version> -> <shared>/<version>

The Windows SDK ships as a self-extracting installer rather than a zip. It is
run with /S (silent) and /D=<dir> (target, must be last and unquoted), which is
the documented unattended form for the LunarG Windows installer.

Usage
-----
    uv run --python 3.12 python -m ya_tools.environment.setup_vulkan_sdk_windows             # reuse installed SDK, or install if missing
    uv run --python 3.12 python -m ya_tools.environment.setup_vulkan_sdk_windows --latest     # query and install the latest SDK
    uv run --python 3.12 python -m ya_tools.environment.setup_vulkan_sdk_windows --version 1.4.321.1
    uv run --python 3.12 python -m ya_tools.environment.setup_vulkan_sdk_windows --force      # reinstall selected SDK even if present

Requires: Python 3.8+, Windows, curl (ships with Windows 10 1803+).
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path
from typing import Iterable

from ya_tools.environment.shared_cache import (
    is_main_repo,
    migrate_legacy_payloads,
    rmtree_writable,
    sdk_payload_root,
)
from ya_tools import launch

from ya_tools.paths import REPO_ROOT  # noqa: E402  (the one path authority)

LATEST_VERSION_URL = "https://vulkan.lunarg.com/sdk/latest/windows.txt"
SDK_URL_TEMPLATE = (
    "https://sdk.lunarg.com/sdk/download/{version}/windows/vulkansdk-windows-X64-{version}.exe"
)

# The Windows SDK uses capitalized directory names, unlike the macOS/Linux ones.
SDK_PLATFORM_DIR = "windows"


def ensure_windows() -> None:
    if sys.platform != "win32":
        sys.exit(f"This script only supports Windows. Current platform: {sys.platform}")


def shared_root() -> Path:
    """The main project's repo-local SDK root (real files)."""
    env_root = os.environ.get("YA_VULKAN_SDK_ROOT")
    if env_root:
        return Path(env_root).expanduser().resolve()
    return sdk_payload_root()


def repo_sdk_root() -> Path:
    """Checkout-local discovery path; entries here are junctions into shared_root()."""
    return REPO_ROOT / "Engine" / "ThirdParty" / "VulkanSDK"


def fetch_latest_version() -> str:
    with urllib.request.urlopen(LATEST_VERSION_URL, timeout=30) as resp:
        return resp.read().decode("utf-8").strip()


def version_key(version: str) -> tuple[int | str, ...]:
    parts: list[int | str] = []
    for token in version.split("."):
        parts.append(int(token) if token.isdigit() else token)
    return tuple(parts)


def download_with_progress(url: str, dst: Path) -> None:
    """Download URL to dst using curl so we get a progress bar + resume support.

    The .part file is pid-unique so concurrent agents never write the same temp
    file; os.replace makes the final file appear atomically.
    """
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_name(dst.name + f".{os.getpid()}.part")
    cmd = [
        "curl",
        "-L",
        "--fail",
        "--progress-bar",
        "-C",
        "-",  # resume if tmp exists
        "-o",
        str(tmp),
        url,
    ]
    print(f"-- Downloading {url}")
    launch.run(cmd, check=True)
    os.replace(tmp, dst)


def _installer_temp_dir() -> Path:
    """A temp directory the installer child can really write to.

    The NSIS installer creates a lock file under %TEMP% before unpacking and
    aborts with "Cannot create lock file ... Access is denied" when it cannot.
    A checkout-local directory is used instead of %TEMP% because it is the one
    location a confined child process is always allowed to write.
    """
    temp = repo_sdk_root() / ".cache" / "installer-tmp"
    temp.mkdir(parents=True, exist_ok=True)
    return temp


def run_installer(installer: Path, install_dest: Path) -> None:
    """Run the LunarG installer headlessly into install_dest.

    The Windows package is a Qt Installer Framework binary -- the same framework the
    macOS package uses -- so the same unattended form applies: a root, licenses
    accepted, defaults for every other answer, and the command confirmed. Without
    these it opens a GUI and waits for a human.

    Three paths are redirected into the checkout, because the framework otherwise
    writes outside it: TMP/TEMP (it creates a cache lock before unpacking) and
    --cache-path (the metadata cache under the per-user profile).
    """
    install_dest.mkdir(parents=True, exist_ok=True)
    temp_dir = _installer_temp_dir()
    cache_dir = temp_dir / "cache"
    cache_dir.mkdir(parents=True, exist_ok=True)
    print(f"-- Running installer -> {install_dest}")
    env = dict(os.environ)
    env["TMP"] = str(temp_dir)
    env["TEMP"] = str(temp_dir)
    completed = launch.run(
        [
            str(installer),
            "--root", str(install_dest),
            "--cache-path", str(cache_dir),
            "--accept-licenses",
            "--default-answer",
            "--confirm-command",
            "install",
        ],
        check=False,
        env=env,
    )
    if completed.returncode != 0:
        raise RuntimeError(f"Vulkan SDK installer failed with exit code {completed.returncode}")


def validate_install(install_root: Path) -> None:
    """Spot-check that the SDK install produced the files we rely on.

    install_root is <shared>/<version>; the payload lives under windows/.
    """
    sdkdir = sdk_root_dir(install_root)
    required = [
        sdkdir / "Include" / "vulkan" / "vulkan.h",
        sdkdir / "Lib" / "vulkan-1.lib",
        sdkdir / "Bin" / "slangc.exe",
    ]
    missing = [str(p) for p in required if not p.exists()]
    if missing:
        raise RuntimeError(
            "Vulkan SDK install looks incomplete, missing:\n  " + "\n  ".join(missing)
        )


def sdk_root_dir(install_root: Path) -> Path:
    """The directory holding Include/Lib/Bin for one installed version.

    The installer may either lay the payload directly in <root>/windows or
    nest it one level deeper, so both are accepted.
    """
    direct = install_root / SDK_PLATFORM_DIR
    if (direct / "Include").is_dir():
        return direct
    nested = sorted(install_root.glob(f"*/{SDK_PLATFORM_DIR}"))
    if nested:
        return nested[0]
    # Some installer builds drop Include/Lib at the root itself.
    if (install_root / "Include").is_dir():
        return install_root
    return direct


def iter_installed_versions(
    root: Path, *, skip_links: bool = False
) -> Iterable[tuple[str, Path]]:
    if not root.exists():
        return []

    installs: list[tuple[str, Path]] = []
    for child in root.iterdir():
        if child.name.startswith("."):
            continue
        if not child.is_dir():
            continue
        if skip_links and is_link(child):
            continue
        installs.append((child.name, child))

    installs.sort(key=lambda item: version_key(item[0]), reverse=True)
    return installs


def is_link(path: Path) -> bool:
    """True for a symlink OR an NTFS junction (a junction is not is_symlink())."""
    if path.is_symlink():
        return True
    try:
        return bool(path.stat().st_file_attributes & 0x400)  # FILE_ATTRIBUTE_REPARSE_POINT
    except (OSError, AttributeError):
        return False


def find_latest_valid_install() -> tuple[str, Path] | None:
    """Latest valid install across the shared root and any legacy
    checkout-local real directories."""
    shared_versions = {version for version, _ in iter_installed_versions(shared_root())}
    candidates = list(iter_installed_versions(shared_root()))
    candidates += [
        (version, install_dest)
        for version, install_dest in iter_installed_versions(
            repo_sdk_root(), skip_links=True
        )
        if version not in shared_versions
    ]
    candidates.sort(key=lambda item: version_key(item[0]), reverse=True)
    for version, install_dest in candidates:
        try:
            validate_install(install_dest)
            return version, install_dest
        except RuntimeError:
            continue
    return None


def ensure_download(version: str, shared_cache: Path) -> Path:
    """Return the cached installer for version, downloading it if absent."""
    exe_path = shared_cache / f"vulkansdk-windows-X64-{version}.exe"
    if exe_path.exists():
        return exe_path
    download_with_progress(SDK_URL_TEMPLATE.format(version=version), exe_path)
    return exe_path


def install_into_shared(version: str, installer: Path) -> Path:
    """Atomically install into shared_root()/<version>."""
    shared = shared_root()
    shared.mkdir(parents=True, exist_ok=True)
    final = shared / version
    tmp = shared / f".installing-{version}-{os.getpid()}"
    if tmp.exists():
        rmtree_writable(tmp)
    try:
        run_installer(installer, tmp)
    except Exception:
        rmtree_writable(tmp)
        raise
    validate_install(tmp)
    try:
        os.rename(tmp, final)
    except OSError:
        # Someone else installed the same version first.
        validate_install(final)
        rmtree_writable(tmp)
    return final


def ensure_checkout_sdk(version: str) -> None:
    """Make this checkout see the main project's SDK install.

    Main project keeps the real install. Linked worktrees get a junction at the
    checkout-local path, which needs neither developer mode nor elevation.
    """
    link = repo_sdk_root() / version
    if is_main_repo():
        if is_link(link):
            print(f"   warn: {link} is a link in the main project; replacing")
            remove_link(link)
        return
    target = shared_root() / version
    if is_link(link):
        try:
            if Path(os.path.realpath(link)) == Path(os.path.realpath(target)):
                return
        except OSError:
            pass
        remove_link(link)
    elif link.exists():
        raise RuntimeError(
            f"{link} is a real directory; run --force to replace it with a shared-cache junction"
        )
    repo_sdk_root().mkdir(parents=True, exist_ok=True)
    completed = launch.run(
        ["cmd", "/c", "mklink", "/J", str(link), str(target)],
        check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(f"Failed to create junction {link} -> {target}")
    print(f"-- Linked {link} -> {target}")


def remove_link(path: Path) -> None:
    """Remove a junction or symlink without touching the target's contents."""
    try:
        path.rmdir()  # works for a junction or a directory symlink
    except OSError:
        path.unlink()


def print_update_hint() -> None:
    print("-- To update the SDK explicitly, run one of:")
    print("   ./ya vulkan-sdk-windows")
    print("   ./ya vulkan-sdk-windows --version <version>")
    print("   (without the launcher: uv run --python 3.12 python -m ya_tools.environment.setup_vulkan_sdk_windows --latest)")
    print(f"-- Shared cache root: {shared_root()}")


def main() -> int:
    ensure_windows()
    migrate_legacy_payloads()

    parser = argparse.ArgumentParser(description=__doc__.splitlines()[1])
    version_group = parser.add_mutually_exclusive_group()
    version_group.add_argument(
        "--version",
        default=os.environ.get("VULKAN_SDK_VERSION") or None,
        help="Pin a specific Vulkan SDK version.",
    )
    version_group.add_argument(
        "--latest",
        action="store_true",
        help="Query and install the latest Vulkan SDK version explicitly.",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Reinstall even if the target directory already exists.",
    )
    args = parser.parse_args()

    if not args.version and not args.latest and not args.force:
        existing = find_latest_valid_install()
        if existing:
            version, install_dest = existing
            ensure_checkout_sdk(version)
            print(f"-- Using installed Vulkan SDK: {version}")
            print(f"-- SDK path: {install_dest}")
            print_update_hint()
            return 0

    if args.latest:
        version = fetch_latest_version()
    elif args.version:
        version = args.version
    else:
        version = fetch_latest_version()

    print(f"-- Vulkan SDK version: {version}")
    print(f"-- Shared cache root: {shared_root()}")

    shared = shared_root()
    shared.mkdir(parents=True, exist_ok=True)
    shared_cache = shared / ".cache"
    install_dest = shared / version

    if args.force:
        print(f"-- Removing existing install at {install_dest}")
        rmtree_writable(install_dest)
        local = repo_sdk_root() / version
        if local.exists() and not is_link(local):
            rmtree_writable(local)

    if install_dest.exists() and not args.force:
        try:
            validate_install(install_dest)
            print(f"-- SDK already installed at {install_dest} (use --force to redo)")
        except RuntimeError as e:
            print(f"-- Existing install is incomplete ({e}); reinstalling")
            rmtree_writable(install_dest)
            install_into_shared(version, ensure_download(version, shared_cache))
    else:
        install_into_shared(version, ensure_download(version, shared_cache))

    ensure_checkout_sdk(version)
    validate_install(install_dest)
    print(f"-- SDK installed at: {install_dest}")
    print(f"-- worktree link: {repo_sdk_root() / version} -> {install_dest}")
    print_update_hint()
    return 0


if __name__ == "__main__":
    sys.exit(main())
