#!/usr/bin/env python3
"""Package TrayMonitor as a clickable .app on a chosen render backend.

usage:
    uv run python Example/TrayMonitor/package.py [--backend vulkan|gl] [--mode release|debug]
                                                 [--quiet]

Every stage runs as a numbered step and long commands stream their own output, so
a one-minute rebuild reads as progress instead of a hang. --quiet keeps only the
step banners, the results and the timings.

The backend is not a runtime flag: a double-clicked bundle has no environment, so
a bundle states its backend by being BUILT with exactly that backend. A GL package
carries no Vulkan backend at all -- no libvulkan, no MoltenVK, no ICD -- which is
also what makes it launchable on a Mac that never had the Vulkan SDK.

Why this lives in the product directory rather than Script/: packaging is product
knowledge (which fonts, which shader manifest, which backend this product ships),
and a product that cannot build its own bundle leaves the repository root owning
it forever. See .agents/plan/tray-host/packaging.md.
"""

from __future__ import annotations

import argparse
import collections
import contextlib
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

# Resolved from this file, never from the working directory: the script is run
# from anywhere (a login item, a CI step, an "uv run" at the repo root).
REPO_ROOT = Path(__file__).resolve().parents[2]
PRODUCT_ROOT = REPO_ROOT / "Example" / "TrayMonitor"

BUNDLE_NAME = "TrayMonitor.app"
EXECUTABLE_NAME = "TrayMonitor"
BUNDLE_IDENTIFIER = "dev.ya.traymonitor"
BUNDLE_DISPLAY_NAME = "Token Monitor"
BUNDLE_VERSION = "0.1.0"

# xmake and codesign colour their output; stripped when the log is not a terminal.
_ANSI = re.compile(r"\x1b\[[0-9;]*m")


class _Output:
    """Per-run console policy.

    One process, one package run, so a module-level instance is the honest scope:
    it keeps _run()'s call sites from having to carry a logging context around for
    a flag that never changes mid-run.
    """

    quiet = False


OUTPUT = _Output()


class _Result:
    """What a finished command left behind.

    stderr is folded into stdout on purpose: the two are forwarded on the same
    stream (an interleaved log is what a reader wants), and keeping both fields
    with that convention leaves the call sites that read output unchanged.
    """

    def __init__(self, returncode: int, lines: list[str]) -> None:
        self.returncode = returncode
        self.lines = lines
        self.stdout = "\n".join(lines)
        self.stderr = ""


def _fail(message: str) -> None:
    """Print a failure that names its cause and stop the package run."""
    print(message, file=sys.stderr)
    raise SystemExit(1)


def _run(
    argv: list[str],
    *,
    cwd: Path | None = None,
    env: dict[str, str] | None = None,
    check: bool = True,
    stream: bool = True,
) -> _Result:
    """Run one command as an argv list: never a shell string, never a pipeline.

    Output is forwarded line by line WHILE the command runs, not printed once it
    exits: a rebuild that takes a minute is exactly the case where a silent script
    looks hung. stream=False is for the calls whose output the script consumes
    itself (otool/lipo/du/codesign) -- forwarding those would be noise.

    On failure the command, its working directory and the tail of its output are
    printed before exiting non-zero: a packaging failure has to name the command
    that failed, not merely report that something failed.
    """
    printable = [str(argument) for argument in argv]
    try:
        process = subprocess.Popen(
            printable,
            cwd=str(cwd) if cwd is not None else None,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
    except FileNotFoundError:
        _fail(f"error: command not found: {printable[0]}")
        raise  # unreachable; keeps the return type honest

    assert process.stdout is not None
    # Only the tail survives: a build log is thousands of lines and the failure
    # report needs its last few, not all of them.
    tail: "collections.deque[str]" = collections.deque(maxlen=200)
    forward = stream and not OUTPUT.quiet
    # Colour belongs to a terminal. A piped log (CI, a pasted report) reads better
    # without xmake's escape codes, and the strings kept for failure reports are
    # then searchable.
    keep_colour = sys.stdout.isatty()
    for line in process.stdout:
        text = line.rstrip("\n")
        if not keep_colour:
            text = _ANSI.sub("", text)
        tail.append(text)
        if forward:
            print(f"  | {text}")
    returncode = process.wait()

    if check and returncode != 0:
        where = f" (cwd {cwd})" if cwd is not None else ""
        _fail(
            f"error: command failed with exit {returncode}{where}\n"
            f"  {' '.join(printable)}\n"
            + "\n".join(list(tail)[-20:])
        )
    return _Result(returncode, list(tail))


def _log_matching(output: str, needles: tuple[str, ...]) -> list[str]:
    return [line for line in output.splitlines() if any(n in line for n in needles)]


def _echo_result(result: _Result, needles: tuple[str, ...]) -> None:
    """Re-print an outcome line the streamed log already carried.

    Only under --quiet: "build ok" and "precompiled 2 shaders" are results, not
    chatter, and --quiet is defined as "no child-process output".
    """
    if not OUTPUT.quiet:
        return
    for line in _log_matching(result.stdout, needles):
        print(f"  {line}")


class _Steps:
    """Numbered stages with a duration each, and the summary at the end.

    The plan is fixed up front (it depends only on the backend) so the numbering is
    real: [3/12] means there are twelve stages and this is the third. A stage whose
    name drifts from the plan is a bug in the script, not a cosmetic detail, so it
    raises instead of silently renumbering.
    """

    def __init__(self, plan: "list[str]") -> None:
        self._plan = plan
        self._index = 0
        self._durations: "list[tuple[str, float]]" = []
        self._started = time.monotonic()

    @contextlib.contextmanager
    def step(self, title: str):
        expected = self._plan[self._index]
        if title != expected:
            raise AssertionError(f"step {self._index + 1} is {title!r}, the plan says {expected!r}")
        self._index += 1
        start = time.monotonic()
        print(f"[{self._index}/{len(self._plan)}] {title}")
        try:
            yield
        except BaseException:
            print(f"  failed after {time.monotonic() - start:.1f}s", file=sys.stderr)
            raise
        elapsed = time.monotonic() - start
        self._durations.append((title, elapsed))
        print(f"  done in {elapsed:.1f}s")

    def summary(self) -> None:
        if not self._durations:
            return
        total = time.monotonic() - self._started
        width = max(len(title) for title, _ in self._durations)
        print()
        print(f"{len(self._durations)} steps in {total:.1f}s")
        for title, elapsed in self._durations:
            print(f"  {title.ljust(width)}  {elapsed:5.1f}s")


def _plan(backend: str) -> "list[str]":
    steps = ["configure", "build TrayMonitor", "build ya-shader-precompile", "dylib closure"]
    if backend == "vulkan":
        steps.append("Vulkan payload")
    steps += [
        "Info.plist",
        "resources",
        "icon",
        "precompile shaders",
        "thin binaries",
        "login item",
        "sign",
        "verify payload",
    ]
    return steps


def _configured_backend() -> str | None:
    """The backend the build tree is currently configured for, from xmake's state.

    None when this checkout has never been configured: that first configure also
    resolves packages, which is the other long silence this script has to explain.
    """
    for config in sorted((REPO_ROOT / ".xmake").glob("*/*/xmake.conf")):
        try:
            text = config.read_text(errors="replace")
        except OSError:
            continue
        match = re.search(r"^\s*ya_vulkan\s*=\s*(true|false)", text, re.MULTILINE)
        if match:
            return "vulkan" if match.group(1) == "true" else "gl"
    return None


def _note_configuration_switch(backend: str) -> None:
    """Say how long the configure step is expected to take, before it runs.

    The user complaint this answers is a minute of silence, and a backend switch is
    where that minute goes: the whole tree is reconfigured and relinked.
    """
    previous = _configured_backend()
    if previous == backend:
        return
    if previous is None:
        print(
            "  note: first configure of this build tree; xmake resolves packages here "
            "and it can take a minute",
            flush=True,
        )
        return
    print(
        f"  note: switching the build tree from {previous} to {backend}: this reconfigures "
        "and relinks, expect ~1 minute. Nothing is hung.",
        flush=True,
    )


def _version_key(path: "Path") -> tuple[int, ...]:
    """Sort key for VulkanSDK/<version>/ dirs: numbers matter, not the text."""
    numbers: "list[int]" = []
    for chunk in path.parent.name.replace("-", ".").split("."):
        if chunk.isdigit():
            numbers.append(int(chunk))
    return tuple(numbers)


def _backend_arguments(backend: str, mode: str) -> list[str]:
    if backend == "gl":
        # OpenGL only. This is what removes Vulkan from the payload AND what makes
        # OpenGL the backend a double-click lands on: selectTrayRenderAPI() falls
        # back to the backend the build carries when YA_RHI says nothing.
        return ["f", "-m", mode, "--ya_vulkan=n", "--ya_opengl=y"]
    # The default development configuration: both backends, Vulkan by default,
    # exactly what this script packaged before the backend argument existed.
    return ["f", "-m", mode, "--ya_vulkan=y", "--ya_opengl=y"]


def _find_vulkan_sdk() -> Path | None:
    sdk_root = REPO_ROOT / "Engine" / "ThirdParty" / "VulkanSDK"
    candidates = sorted((p for p in sdk_root.glob("*/macOS") if p.is_dir()), key=_version_key)
    return candidates[-1] if candidates else None



def _optional(source: "Path", destination: "Path") -> bool:
    """Copy when present; a missing optional asset is not a packaging failure."""
    if not source.is_file():
        return False
    shutil.copy2(source, destination)
    return True


def _copy_dylib_closure(binary: "Path", build_dir: "Path", destination: "Path") -> tuple[int, list[str]]:
    """Copy only the transitive @rpath closure of the binary.

    Copying every dylib in the build dir pulled in other examples' libraries and
    made a 188MB bundle.
    """
    queue: list[Path] = [binary]
    copied: set[str] = set()
    missing: list[str] = []
    while queue:
        current = queue.pop()
        result = _run(["otool", "-L", str(current)], check=False, stream=False)
        for line in result.stdout.splitlines()[1:]:
            if not line.strip():
                continue
            dependency = line.strip().split(" ")[0]
            name = os.path.basename(dependency)
            if name in copied:
                continue
            source = build_dir / name
            if source.exists():
                shutil.copy2(source.resolve(), destination / name)
                copied.add(name)
                queue.append(destination / name)
            elif dependency.startswith("@rpath/"):
                missing.append(name)
    return len(copied), sorted(set(missing))


def _write_info_plist(app: "Path", backend: str) -> None:
    """YARenderAPI is not a LaunchServices key.

    It records what this bundle was BUILT to render with, where a QA script and a
    human can read it back.
    """
    api = "opengl" if backend == "gl" else "vulkan"
    plist = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>          <string>{EXECUTABLE_NAME}</string>
    <key>CFBundleIdentifier</key>          <string>{BUNDLE_IDENTIFIER}</string>
    <key>CFBundleName</key>                <string>{BUNDLE_DISPLAY_NAME}</string>
    <key>CFBundleIconFile</key>            <string>{EXECUTABLE_NAME}</string>
    <key>CFBundlePackageType</key>         <string>APPL</string>
    <key>CFBundleShortVersionString</key>  <string>{BUNDLE_VERSION}</string>
    <key>CFBundleVersion</key>             <string>1</string>
    <key>LSMinimumSystemVersion</key>      <string>13.0</string>
    <key>LSUIElement</key>                 <true/>
    <key>NSHighResolutionCapable</key>     <true/>
    <key>YARenderAPI</key>                 <string>{api}</string>
</dict>
</plist>
"""
    (app / "Contents" / "Info.plist").write_text(plist, encoding="utf-8")


def _write_vulkan_icd(app: "Path") -> None:
    icd_dir = app / "Contents" / "Resources" / "icd.d"
    icd_dir.mkdir(parents=True, exist_ok=True)
    (icd_dir / "MoltenVK_icd.json").write_text(
        """{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "../../Frameworks/lib/libMoltenVK.dylib",
        "api_version": "1.4.0",
        "is_portability_driver": true
    }
}
""",
        encoding="utf-8",
    )


def _stage_resources(app: "Path") -> None:
    """Self-contained subset instead of a symlink.

    The tray reads shader sources (for the precompile step and error text) and the
    fonts; a full Engine tree is 55MB of assets this app never touches.
    """
    resources = app / "Contents" / "Resources"
    engine_dst = resources / "Engine"
    if engine_dst.exists():
        shutil.rmtree(engine_dst)
    (engine_dst / "Content" / "Fonts").mkdir(parents=True, exist_ok=True)
    (engine_dst / "Intermediate").mkdir(parents=True, exist_ok=True)
    shutil.copytree(REPO_ROOT / "Engine" / "Shader", engine_dst / "Shader")

    # Subsets, not the full faces: the UI draws latin labels, digits and the
    # refresh arrow (U+21BB); CJK comes from the system font stack. 86KB + 44KB
    # instead of 1.1MB. seguiemj.ttf alone is 12MB of emoji this app never shows.
    fonts_src = REPO_ROOT / "Engine" / "Content" / "Fonts"
    fonts_dst = engine_dst / "Content" / "Fonts"
    shutil.copy2(fonts_src / "Subset" / "Inter-Subset.ttf", fonts_dst / "Inter-Regular.ttf")
    shutil.copy2(
        fonts_src / "Subset" / "JetBrainsMono-Subset.ttf", fonts_dst / "JetBrainsMono-Medium.ttf"
    )
    _optional(fonts_src / "Inter-OFL.txt", fonts_dst / "Inter-OFL.txt")

    branding_dst = engine_dst / "Content" / "Branding"
    branding_dst.mkdir(parents=True, exist_ok=True)
    _optional(
        REPO_ROOT / "Engine" / "Content" / "Branding" / "tray-icon.png",
        branding_dst / "tray-icon.png",
    )



def _stage_icon(app: "Path") -> None:
    """Generate the .icns from the checked-in PNG when it is missing.

    The repo carries one source image instead of a binary icon set.
    """
    png = REPO_ROOT / "Engine" / "Content" / "Branding" / "TrayMonitor-Icon.png"
    icns = REPO_ROOT / "build" / "TrayMonitor.icns"
    if not icns.is_file() and png.is_file():
        iconset = REPO_ROOT / "build" / "TrayMonitor.iconset"
        if iconset.exists():
            shutil.rmtree(iconset)
        iconset.mkdir(parents=True)
        for size in (16, 32, 128, 256, 512):
            _run(["sips", "-z", str(size), str(size), str(png),
                  "--out", str(iconset / f"icon_{size}x{size}.png")])
            _run(["sips", "-z", str(size * 2), str(size * 2), str(png),
                  "--out", str(iconset / f"icon_{size}x{size}@2x.png")])
        _run(["iconutil", "-c", "icns", str(iconset), "-o", str(icns)], check=False)
    if icns.is_file():
        shutil.copy2(icns, app / "Contents" / "Resources" / f"{EXECUTABLE_NAME}.icns")


def _precompile_shaders(app: "Path", binary_dir: "Path", sdk: Path | None) -> None:
    """Compile every shader in the recorded manifest into the bundle SPIR-V cache.

    The manifest is a RECORDED artifact (one JSON line per ShaderDesc the product
    asks for), not a hand-written list: regenerate it after changing what the
    product draws. It is also per-backend -- the GL cache key carries an extra
    define -- so it holds one line per backend that ships. To re-record:

        YA_SHADER_MANIFEST=Example/TrayMonitor/Resources/shaders.jsonl
        TOKEN_MONITOR_SHOW_POPUP=1 TOKEN_MONITOR_AUTOQUIT=6 <dev binary>
    """
    manifest = PRODUCT_ROOT / "Resources" / "shaders.jsonl"
    if not manifest.is_file():
        print("  (no shader manifest; skipping precompile)", file=sys.stderr)
        return

    tool = binary_dir / "ya-shader-precompile"
    resources = app / "Contents" / "Resources"
    env = dict(os.environ)
    if sdk is not None:
        # The tool links the RHI, and a Vulkan-enabled build links the loader with
        # it (@rpath/libvulkan.1.dylib). The build directory does not carry that
        # dylib -- the SDK lib dir does -- so without this the tool dies in dyld
        # before compiling anything and the bundle ships no shader cache.
        sdk_lib = str(sdk / "lib")
        inherited = env.get("DYLD_LIBRARY_PATH")
        env["DYLD_LIBRARY_PATH"] = f"{sdk_lib}:{inherited}" if inherited else sdk_lib

    result = _run(
        [str(tool), str(manifest), "Engine/Shader/Slang", "Engine/Intermediate/Shader/Slang"],
        cwd=resources,
        env=env,
        check=False,
    )
    output = result.stdout + result.stderr
    _echo_result(result, ("precompiled", "FAILED"))

    # A failed precompile used to scroll by: the bundle then shipped without a
    # shader cache and drew nothing. It is an error now.
    if result.returncode != 0 or "FAILED" in output:
        tail = "\n".join(output.splitlines()[-20:])
        _fail(
            "error: the offline shader precompile failed; this bundle would draw nothing\n"
            f"  {tool} {manifest} (cwd {resources})\n"
            f"{tail}"
        )


def _thin_universal_dylibs(app: "Path") -> None:
    """MoltenVK and the loader ship universal; keep only this build architecture."""
    dylibs = sorted((app / "Contents" / "Frameworks").glob("*.dylib"))
    dylibs += sorted((app / "Contents" / "Frameworks" / "lib").glob("*.dylib"))
    for dylib in dylibs:
        info = _run(["lipo", "-info", str(dylib)], check=False, stream=False).stdout
        if "x86_64" not in info:
            continue
        thinned = dylib.with_name(dylib.name + ".thin")
        result = _run(["lipo", "-thin", "arm64", "-output", str(thinned), str(dylib)], check=False)
        if result.returncode == 0 and thinned.exists():
            thinned.replace(dylib)
            print(f"  thinned {dylib.name}")


def _write_login_item(app: "Path") -> None:
    """Login item template; installing it is the user call (Example/TrayMonitor/Tools/install_login_item.py)."""
    executable = app / "Contents" / "MacOS" / EXECUTABLE_NAME
    plist = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>             <string>{BUNDLE_IDENTIFIER}</string>
    <key>ProgramArguments</key>  <array><string>{executable}</string></array>
    <key>RunAtLoad</key>         <true/>
    <key>KeepAlive</key>         <false/>
    <key>ProcessType</key>       <string>Interactive</string>
</dict>
</plist>
"""
    (app / "Contents" / "Resources" / f"{BUNDLE_IDENTIFIER}.plist").write_text(
        plist, encoding="utf-8"
    )


def _sign(app: "Path") -> None:
    """Sign bottom-up instead of --deep.

    The nested dylibs must be sealed before the app, and --deep trips over
    non-bundle directories inside Frameworks.
    """
    nested = sorted((app / "Contents" / "Frameworks").glob("*.dylib"))
    nested += sorted((app / "Contents" / "Frameworks" / "lib").glob("*.dylib"))
    for library in nested:
        _run(["codesign", "--force", "--sign", "-", str(library)], check=False, stream=False)

    # Its only chatter is "replacing existing signature", the normal case when
    # re-signing a bundle that already has an ad-hoc signature: not printed.
    _run(["codesign", "--force", "--sign", "-", str(app)], check=False, stream=False)

    if _run(["codesign", "--verify", "--strict", str(app)], check=False, stream=False).returncode == 0:
        print("  signature: ad-hoc, verified")
    else:
        print("warning: ad-hoc codesign verification failed", file=sys.stderr)


def _assert_payload(app: "Path", backend: str, mode: str) -> None:
    """What the bundle IS, checked rather than intended.

    A GL package that still carries a Vulkan dependency (a stale libya-*.dylib
    from an earlier Vulkan build is the usual cause) is the failure this script
    exists to prevent, so it is an error here instead of a crash on the user
    machine.
    """
    contents = app / "Contents"
    machos = [
        path
        for path in contents.rglob("*")
        if path.is_file() and (path.suffix == ".dylib" or path.parent.name == "MacOS")
    ]
    references = []
    for macho in sorted(machos):
        output = _run(["otool", "-L", str(macho)], check=False, stream=False).stdout
        hits = [
            line.strip().split(" ")[0]
            for line in output.splitlines()[1:]
            if "libvulkan" in line.lower() or "libmoltenvk" in line.lower()
        ]
        if hits:
            references.append(f"  {macho.name}: {' '.join(hits)}")

    payload = sorted(
        str(path.relative_to(app))
        for path in contents.rglob("*")
        if "vulkan" in path.name.lower()
        or "moltenvk" in path.name.lower()
        or path.name == "icd.d"
    )

    if backend == "gl":
        if references or payload:
            problems = ["error: this GL package still depends on Vulkan:"]
            problems.extend(references)
            problems.extend(f"  {name}" for name in payload)
            problems.append("  (rebuild after removing stale dylibs:")
            problems.append(f"   rm -f build/macosx/arm64/{mode}/libya-*.dylib && xmake b TrayMonitor)")
            _fail("\n".join(problems))
        print("  backend: opengl (no libvulkan / libMoltenVK / icd.d, verified)")
        return

    for required in (
        "Contents/Frameworks/lib/libMoltenVK.dylib",
        "Contents/Resources/icd.d/MoltenVK_icd.json",
    ):
        if not (app / required).exists():
            _fail(f"error: missing {required} in {app}")
    print("  backend: vulkan (MoltenVK + loader + ICD shipped, verified)")


def package(backend: str, mode: str) -> int:
    steps = _Steps(_plan(backend))
    binary_dir = REPO_ROOT / "build" / "macosx" / "arm64" / mode
    binary = binary_dir / EXECUTABLE_NAME
    app = REPO_ROOT / "build" / "dist" / BUNDLE_NAME

    # Package what we ship, not whatever binary happens to be lying around: the
    # precompile step below needs the current CLI, and a stale build is the
    # difference between "packaged with a prebuilt shader cache" and "packaged
    # with nothing".
    with steps.step("configure"):
        _note_configuration_switch(backend)
        _run(["xmake", *_backend_arguments(backend, mode)], cwd=REPO_ROOT)

    for target in (EXECUTABLE_NAME, "ya-shader-precompile"):
        # The precompile tool lives in the shader-compiler module; built separately
        # because xmake takes one target per invocation here.
        with steps.step(f"build {target}"):
            _echo_result(_run(["xmake", "b", "-y", target], cwd=REPO_ROOT), ("build ok",))

    if not binary.is_file():
        _fail(f"error: missing {binary} (build TrayMonitor first)")

    sdk = None
    if backend == "vulkan":
        sdk = _find_vulkan_sdk()
        if sdk is None:
            _fail(
                "error: no Vulkan SDK under "
                f"{REPO_ROOT / 'Engine' / 'ThirdParty' / 'VulkanSDK'}"
            )

    if app.exists():
        shutil.rmtree(app)
    (app / "Contents" / "MacOS").mkdir(parents=True)
    (app / "Contents" / "Frameworks" / "lib").mkdir(parents=True)
    (app / "Contents" / "Resources").mkdir(parents=True)

    executable = app / "Contents" / "MacOS" / EXECUTABLE_NAME
    shutil.copy2(binary, executable)

    frameworks = app / "Contents" / "Frameworks"
    with steps.step("dylib closure"):
        copied, unresolved = _copy_dylib_closure(binary, binary_dir, frameworks)
        print(f"  dylibs in bundle: {copied}")
        if unresolved:
            print(f"  unresolved @rpath: {', '.join(unresolved)}")

    # The Vulkan driver stack, and nothing of it for a GL package: MoltenVK, the
    # loader and the ICD manifest are exactly the payload a GL bundle does not
    # ship.
    if sdk is not None:
        with steps.step("Vulkan payload"):
            shutil.copy2(
                sdk / "lib" / "libMoltenVK.dylib", frameworks / "lib" / "libMoltenVK.dylib"
            )
            loader = sdk / "lib" / "libvulkan.1.dylib"
            if loader.is_file():
                shutil.copy2(loader, frameworks / "libvulkan.1.dylib")
            _write_vulkan_icd(app)

    _run(
        ["install_name_tool", "-add_rpath", "@executable_path/../Frameworks", str(executable)],
        check=False,
        stream=False,
    )

    with steps.step("Info.plist"):
        _write_info_plist(app, backend)
    with steps.step("resources"):
        _stage_resources(app)
    with steps.step("icon"):
        _stage_icon(app)
    with steps.step("precompile shaders"):
        _precompile_shaders(app, binary_dir, sdk)
    with steps.step("thin binaries"):
        _thin_universal_dylibs(app)
    with steps.step("login item"):
        _write_login_item(app)
    with steps.step("sign"):
        _sign(app)
    with steps.step("verify payload"):
        _assert_payload(app, backend, mode)

    steps.summary()

    print(f"built {app}")
    size = _run(["du", "-sh", str(app)], check=False, stream=False).stdout.split("\t")[0].strip()
    if size:
        print(f"  size: {size}")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        prog="package.py",
        description="Package TrayMonitor as a clickable .app on a chosen render backend.",
        epilog=(
            "The backend is baked in at build time: a double-clicked bundle has no "
            "environment, so a GL package is built without the Vulkan backend at all."
        ),
    )
    parser.add_argument(
        "--backend", choices=("vulkan", "gl", "opengl"), default="vulkan",
        help="render backend this bundle is built for (default: vulkan)",
    )
    parser.add_argument(
        "--mode", choices=("release", "debug"), default="release",
        help="build mode to package (default: release)",
    )
    parser.add_argument(
        "--quiet", action="store_true",
        help="no child-process output: step banners, results and timings only",
    )
    arguments = parser.parse_args(argv)
    OUTPUT.quiet = arguments.quiet
    backend = "gl" if arguments.backend == "opengl" else arguments.backend
    return package(backend, arguments.mode)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
