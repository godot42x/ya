#!/usr/bin/env python3
"""Capability gate: a REAL program must start on the backend that was ASKED for, reach its frame
budget, and (Vulkan) be validated by a layer that is actually in the instance chain.

Freshness comes from the build proof, not from mtimes
-----------------------------------------------------
`Script/ya_tools/build/proof.py` records, per build ROOT and active config, the content digest of the
conservative input superset, the generated outputs, and the content hash of every artifact in that
root whole closure -- written only when the build succeeded and its inputs did not move during it.
This gate only CHECKS those proofs. It never compares mtimes: a rebuilt shared library leaves the exe
untouched, and a regenerated header rewrites its mtime with identical content, so time cannot answer
"is this artifact the product of these inputs".

Required roots: the runtime, the project package the run loads, and (for --editor) the editor library.
Their target names come from the XMake graph, not from a hand-written list.

Four-way classification
-----------------------
* GREEN  -- exit 0, no red marker, the log names the REQUESTED backend, the frame budget was reached,
            and (Vulkan) validation is proven to be in the instance chain.
* AMBER  -- the environment cannot answer (no binary, no SDK, no manifest, no display), or the run
            exited 0 without the evidence above, or a required proof is missing / built for another
            config. Never blocks by default; --strict makes it a failure.
* STALE  -- a proof exists but its inputs, generated outputs or closure artifacts no longer match.
* RED    -- the program exists and the environment is ready, yet it failed or contradicted the request:
            exit != 0, a VUID-, a "Validation Error", an engine [Error], a leak line, a backend that is
            not the one requested, or fewer frames than asked for.

Self-heal without guessing
--------------------------
When a proof is missing or stale and the project IS configured, the gate runs ONE incremental build
through the existing wrapper (Script/agent/ya_build.py) for exactly the required roots, then re-checks
once. It never reconfigures, never picks another mode or architecture, and never retries in a loop: a
failure or a concurrent input change is reported honestly as not green. No configure -> AMBER naming
./ya cfg.

Usage
-----
    uv run --python 3.12 python Engine/Test/Integration/capability_gate.py --backend vulkan --strict
    uv run --python 3.12 python Engine/Test/Integration/capability_gate.py --self-test
"""
from __future__ import annotations

import argparse
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path
from ya_tools import launch  # the one place this tooling records a child process

from ya_tools.paths import REPO_ROOT as ROOT
from ya_tools.build import lease, vulkan_sdk  # noqa: E402  (after sys.path: a script, not a package)

PROJECT = "Example/HelloMaterial/HelloMaterial.yaproject"
PROJECT_ROOT_TARGET = "HelloMaterial"
EDITOR_ROOT_TARGET = "ya-game-editor"
RUNTIME_TARGET = "ya-runtime"
LAYER_NAME = "VK_LAYER_KHRONOS_validation"
ANSI = re.compile(r"\x1b\[[0-9;]*m")
LOG_DIR = ROOT / "build" / "capability-gate"
BUILD_WRAPPER = ROOT / "Script" / "agent" / "ya_build.py"

EXIT_GREEN = 0
EXIT_RED = 1
EXIT_AMBER = 2
EXIT_STALE = 3

FRAMES_BACKEND = 30
FRAMES_EDITOR = 15

LEAK_MARKERS = (
    ("VMA Leak", "VMA reported an unreleased allocation"),
    ("UNFREED ALLOCATION", "an allocation was never freed"),
    ("LeakSanitizer", "a leak sanitizer report"),
    ("SUMMARY: AddressSanitizer", "an ASan summary (memory error or leak)"),
)

BACKEND_LINE = re.compile(r"render backend:\s*(?P<name>[A-Za-z]+)")
FRAME_DONE = re.compile(r"requested graceful shutdown after frame\s+(?P<frames>\d+)")
ENGINE_LAYER_LINE = re.compile(r"Final Layer\[\d+\]:\s*" + re.escape(LAYER_NAME))
INSERT_EVIDENCE = re.compile(r"\binsert(ing|ed)?\b[^\n]*" + re.escape(LAYER_NAME), re.IGNORECASE)
NEGATION = re.compile(r"\b(not|no|never|skip(ped|ping)?|disabl(ed|ing)|refus(ed|ing))\b", re.IGNORECASE)
LOAD_ONLY = re.compile(r"loading\s+layer\s+library[^\n]*" + re.escape(LAYER_NAME), re.IGNORECASE)


def _load(name: str, relative: str):
    path = ROOT / relative
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def _smoke():
    """The ONE red-marker list, imported rather than copied."""
    return _load("ya_smoke_runtime", "Engine/Test/Integration/render/smoke_runtime.py")


def _proof():
    """The ONE proof/graph implementation, shared with the build entry and the wasm check."""
    return _load("ya_build_proof", "Script/ya_tools/build/proof.py")


@dataclass
class CheckResult:
    name: str
    status: str
    detail: str
    log_path: Path | None = None
    hits: tuple[str, ...] = ()


def actual_backend(output: str) -> str | None:
    for line in ANSI.sub("", output).splitlines():
        match = BACKEND_LINE.search(line)
        if match:
            return match.group("name")
    return None


def frames_completed(output: str) -> int | None:
    found = None
    for line in ANSI.sub("", output).splitlines():
        match = FRAME_DONE.search(line)
        if match:
            found = int(match.group("frames"))
    return found


def layer_evidence(output: str) -> tuple[bool, str]:
    """Whether the layer is PROVEN to be in the instance chain, and the evidence (or why it is not)."""
    body = ANSI.sub("", output)
    for line in body.splitlines():
        if INSERT_EVIDENCE.search(line) and not NEGATION.search(line):
            return True, "loader inserted it into the instance: " + line.strip()[:140]
    for line in body.splitlines():
        if ENGINE_LAYER_LINE.search(line):
            return True, "engine named it in Final Layer[i] on a run that reached its frame budget"
    for line in body.splitlines():
        if "is not supported by the" in line and LAYER_NAME in line:
            return False, "the loader refused the engine request: " + line.strip()[:140]
    if LOAD_ONLY.search(body):
        return False, ("the loader LOADED the library but nothing shows an insert into the instance "
                       "chain -- loaded is not inserted")
    return False, "no evidence the validation layer is in the instance chain"


def judge(name: str, code: int, output: str, require_layer: bool,
          expect_backend: str | None = None, expect_frames: int | None = None) -> CheckResult:
    """The ONE verdict function. Every status below is exercised by --self-test."""
    verdict, reason = _smoke().classify(code, output)
    if verdict == "BLOCKED":
        # The smoke classifier reports this when the machine could not answer (another instance holds the project
        # lock, or something it needs is missing). That is this gate's AMBER: nothing about the tree was measured.
        return CheckResult(name, "amber", reason)
    if verdict != "GREEN":
        return CheckResult(name, "red", reason)
    body = ANSI.sub("", output)
    for marker, why in LEAK_MARKERS:
        hits = [line for line in body.splitlines() if marker in line]
        if hits:
            return CheckResult(name, "red", str(len(hits)) + " line(s) with " + marker + ": " + why,
                               hits=(hits[0].strip()[:200],))
    if expect_backend is not None:
        got = actual_backend(output)
        if got is None:
            return CheckResult(name, "amber", "exit 0 but the log names no render-backend line -- the "
                                              "program never reached backend selection")
        if got.lower() != expect_backend.lower():
            return CheckResult(name, "red",
                               "requested " + expect_backend + " but the log says it started " + got,
                               hits=("render backend: " + got,))
    if expect_frames is not None:
        done = frames_completed(output)
        if done is None:
            return CheckResult(name, "amber", "exit 0 but no frame-budget line -- the run may have been a "
                                              "backstop stop, not a completed budget")
        if done < expect_frames:
            return CheckResult(name, "red",
                               "reached " + str(done) + " frame(s) of the " + str(expect_frames)
                               + " requested", hits=("graceful shutdown after frame " + str(done),))
    if require_layer:
        proven, why = layer_evidence(output)
        if not proven:
            return CheckResult(name, "amber", "exit 0 but " + why + " -- validation not proven")
        return CheckResult(name, "green", "exit 0, " + why)
    return CheckResult(name, "green", "exit 0")


def run(command: list[str], env: dict[str, str], timeout: int = 300) -> tuple[int, str]:
    # Reader: a validated run reads a binary that a build produced, and must not overlap a
    # configure or a build of the same checkout (a writer waits for readers, readers coexist).
    try:
        with lease.reading("capability gate", checkout=ROOT):
            completed = launch.run(command, cwd=ROOT, env=env, capture_output=True,
                                       text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return 124, "timed out"
    except (OSError, lease.LeaseTimeout) as error:
        return 127, str(error)
    return completed.returncode, (completed.stdout + completed.stderr)


def save_log(name: str, output: str) -> Path:
    LOG_DIR.mkdir(parents=True, exist_ok=True)
    path = LOG_DIR / (name + ".log")
    path.write_text(ANSI.sub("", output), encoding="utf-8", errors="replace")
    return path


def first_evidence(output: str, limit: int = 3) -> tuple[str, ...]:
    body = ANSI.sub("", output)
    wanted = [marker for marker, _ in _smoke().RED_MARKERS] + [marker for marker, _ in LEAK_MARKERS]
    hits: list[str] = []
    for marker in wanted:
        for line in body.splitlines():
            if marker in line:
                hits.append(line.strip()[:200])
                break
        if len(hits) >= limit:
            return tuple(hits)
    for line in body.splitlines():
        if LAYER_NAME in line:
            hits.append(line.strip()[:200])
            break
    return tuple(hits[:limit])


def library_path_var() -> str:
    if sys.platform == "darwin":
        return "DYLD_LIBRARY_PATH"
    if sys.platform == "win32":
        return "PATH"
    return "LD_LIBRARY_PATH"


def vulkan_sdk_root() -> Path | None:
    """The SDK this checkout links, from the one selection (configured graph, then on-disk fallback).

    A private scan here could name a different version than the binary was built against, which is
    the one thing a validation-layer check must not do: the layer would come from another install.
    """
    sdk = vulkan_sdk.selected()
    return sdk.directory if sdk is not None else None


def layer_manifest_dir(sdk: Path) -> Path | None:
    for relative in ("share/vulkan/explicit_layer.d", "etc/vulkan/explicit_layer.d"):
        candidate = sdk / relative
        if candidate.is_dir():
            return candidate
    return None


def prepend_path(env: dict[str, str], key: str, value: Path) -> None:
    separator = ";" if sys.platform == "win32" else ":"
    current = env.get(key, "")
    env[key] = str(value) + (separator + current if current else "")


def backend_env(backend: str) -> tuple[dict[str, str], str]:
    """Backend PINNED; the shared loader library is reachable for EVERY backend (the dual binary links
    @rpath/libvulkan even when it runs GL), but only Vulkan needs a layer manifest."""
    env = dict(os.environ)
    env.pop("YA_RHI", None)
    env["YA_RHI"] = "vulkan" if backend == "vulkan" else "opengl"
    env["YA_DESKTOP_NOTICE"] = "0"
    sdk = vulkan_sdk_root()
    if sdk is not None:
        lib = sdk / "lib" if (sdk / "lib").is_dir() else sdk / "lib64"
        prepend_path(env, library_path_var(), lib)
    if backend != "vulkan":
        return env, ""
    if sdk is None:
        return env, "no Vulkan SDK under Engine/ThirdParty/VulkanSDK (bootstrap the worktree)"
    manifest = layer_manifest_dir(sdk)
    if manifest is None:
        return env, "no explicit layer manifest under " + str(sdk)
    if not (manifest / "VkLayer_khronos_validation.json").is_file():
        shipped = ", ".join(sorted(p.stem for p in manifest.glob("VkLayer_*.json")))
        return env, "this SDK ships no validation layer manifest (" + shipped + ")"
    env["VK_LAYER_PATH"] = str(manifest)
    env["VK_INSTANCE_LAYERS"] = LAYER_NAME
    env["VK_LOADER_DEBUG"] = "layer"
    return env, ""


def check(binary: Path, name: str, backend: str, frames: int, editor: bool = False) -> CheckResult:
    env, problem = backend_env(backend)
    if problem:
        return CheckResult(name, "amber", problem)
    command = [str(binary), "--ya-project=" + PROJECT, "--exit-after-frame=" + str(frames),
               "--width=1280", "--height=800", "--max-lifetime-seconds=90"]
    if editor:
        command.insert(1, "--editor")
    code, output = run(command, env)
    result = judge(name, code, output, require_layer=(backend == "vulkan"),
                   expect_backend=backend, expect_frames=frames)
    if result.status != "green":
        result.log_path = save_log(name, output)
        result.hits = result.hits or first_evidence(output)
    return result


def report(results: list[CheckResult], strict: bool) -> int:
    codes = {"green": EXIT_GREEN, "amber": EXIT_AMBER, "stale": EXIT_STALE, "red": EXIT_RED}
    worst = EXIT_GREEN
    for result in results:
        print("capability[" + result.name + "] " + result.status.upper() + ": " + result.detail)
        for hit in result.hits:
            print("    " + hit)
        if result.log_path is not None:
            print("    full log: " + str(result.log_path))
        code = codes[result.status]
        if result.status == "amber" and not strict:
            code = EXIT_GREEN
        worst = max(worst, code)
    return worst


REAL_VULKAN = "\n".join([
    "[Info] Core AppLifecycle.cpp:245       Using Vulkan RHI (from YA_RHI environment variable)",
    "[Info] Core AppLifecycle.cpp:263       render backend: Vulkan",
    "[Info] Core VulkanRender.cpp:1460      Final Layer Names(0):",
    "[Info] Core AppAutomation.cpp:1084     Automation requested graceful shutdown after frame 30",
    "[Info] Core AppKernel.cpp:124          App loop exited: reason=app-requested-close after 30 frames",
])
REAL_GL = "\n".join([
    "[Info] Core AppLifecycle.cpp:263       render backend: OpenGL",
    "[Info] Core AppAutomation.cpp:1084     Automation requested graceful shutdown after frame 30",
])
LOADER_INSERT = '[Vulkan Loader] Insert instance layer "VK_LAYER_KHRONOS_validation"'
LOADER_LOAD_ONLY = "[Vulkan Loader] Loading layer library /sdk/lib/libVkLayer_khronos_validation.dylib"
LOADER_NEGATED = "[Vulkan Loader] not enabling layer VK_LAYER_KHRONOS_validation"
ENGINE_LAYER = "[Info] Core VulkanRender.cpp:1460        Final Layer[0]: VK_LAYER_KHRONOS_validation"


def proof_cases() -> list[tuple[str, str]]:
    """Every proof verdict, through record()/verify() with real files and a fake builder."""
    p = _proof()
    out: list[tuple[str, str]] = []
    now = 1_700_000_000.0
    with tempfile.TemporaryDirectory(prefix="ya-cap-proof-") as temporary:
        root = Path(temporary)
        for folder in ("src", "bin", "Engine/Shader/Slang/Generated", "Engine/Source"):
            (root / folder).mkdir(parents=True, exist_ok=True)
        source = root / "src/main.cpp"
        source.write_text("v1", encoding="utf-8")
        slang = root / "Engine/Shader/Slang/x.slang"
        slang.write_text("s1", encoding="utf-8")
        # The generated tree separates human-readable headers (0_include/) from
        # machine products (meta/); the proof must cover both nested dirs.
        generated = root / "Engine/Shader/Slang/Generated/0_include/g.h"
        generated.parent.mkdir(parents=True, exist_ok=True)
        generated.write_text("g1", encoding="utf-8")
        meta = root / "Engine/Shader/Slang/Generated/meta/g.reflection.json"
        meta.parent.mkdir(parents=True, exist_ok=True)
        meta.write_text("{}", encoding="utf-8")
        stamp = root / "Engine/Shader/Slang/Generated/meta/g.stamp"
        stamp.write_text("1", encoding="utf-8")
        root_xmake = root / "xmake.lua"
        root_xmake.write_text("-- root", encoding="utf-8")
        engine_xmake = root / "Engine/YA.xmake.lua"
        engine_xmake.write_text("-- engine", encoding="utf-8")
        source_xmake = root / "Engine/Source/Source.xmake.lua"
        source_xmake.write_text("-- src", encoding="utf-8")
        exe = root / "bin/ya-runtime"
        exe.write_text("bin1", encoding="utf-8")
        lib = root / "bin/libya-rhi.dylib"
        lib.write_text("lib1", encoding="utf-8")
        targets = {
            "ya-runtime": p.Target("ya-runtime", "ya-runtime", "bin/ya-runtime", "binary",
                                   ["src/main.cpp", "Engine/Shader/Slang/Generated/0_include/g.h"], ["ya-rhi"]),
            "ya-rhi": p.Target("ya-rhi", "libya-rhi.dylib", "bin/libya-rhi.dylib", "shared",
                               ["src/main.cpp"], []),
            "ya-header-only": p.Target("ya-header-only", "", "", "phony", [], []),
        }
        active = {"plat": "macosx", "arch": "arm64", "mode": "release"}
        roots = ["ya-runtime"]

        def verdict() -> str:
            return p.verify(root, targets, active, roots)[0]

        def ok_build() -> int:
            return 0

        inputs = p.input_paths(root, targets, "ya-runtime")
        wanted = ("xmake.lua", "Engine/YA.xmake.lua", "Engine/Source/Source.xmake.lua")
        out.append(("real build definitions are inputs",
                    "yes" if all(name in inputs for name in wanted) else "no"))
        formats = p.generated_paths(root, targets, "ya-runtime")
        covered = [suffix for suffix in (".h", ".json", ".stamp")
                   if any(entry.endswith(suffix) for entry in formats)]
        nested = [entry for entry in formats if "/Generated/0_include/" in entry
                  or "/Generated/meta/" in entry]
        out.append(("generated outputs cover include+meta",
                    "yes" if len(covered) == 3 and len(nested) == 3 else
                    "no:" + ",".join(covered) + "|nested=" + str(len(nested))))

        p.record(root, targets, active, roots, ok_build)
        out.append(("clean build records a proof", verdict()))
        p.record(root, targets, active, roots, lambda: 1)
        out.append(("failed build leaves no proof", verdict()))

        p.record(root, targets, active, roots, ok_build)

        def raising() -> int:
            raise KeyboardInterrupt("simulated kill")

        try:
            p.record(root, targets, active, roots, raising)
            out.append(("builder raising leaves no proof", verdict()))
        except KeyboardInterrupt:
            out.append(("builder raising leaves no proof", verdict()))

        def concurrent() -> int:
            source.write_text("v2", encoding="utf-8")
            return 0

        p.record(root, targets, active, roots, ok_build)
        p.record(root, targets, active, roots, concurrent)
        out.append(("input changed during the build -> no proof", verdict()))

        p.record(root, targets, active, roots, ok_build)
        os.utime(source, (now, now))
        out.append(("same content, new mtime -> ok", verdict()))

        stat = source.stat()
        source.write_text("v3", encoding="utf-8")
        os.utime(source, (stat.st_atime, stat.st_mtime))
        out.append(("same mtime, changed content -> stale", verdict()))

        p.record(root, targets, active, roots, ok_build)
        slang.write_text("s2", encoding="utf-8")
        out.append(("Slang source change -> stale", verdict()))

        p.record(root, targets, active, roots, ok_build)
        root_xmake.write_text("-- changed", encoding="utf-8")
        out.append(("build definition change -> stale", verdict()))

        p.record(root, targets, active, roots, ok_build)
        generated.write_text("g2", encoding="utf-8")
        out.append(("generated output changed outside a build -> artifact-changed", verdict()))

        p.record(root, targets, active, roots, ok_build)
        extra = root / "Engine/Shader/Slang/Generated/meta/extra.reflection.json"
        extra.write_text("new", encoding="utf-8")
        out.append(("generated file ADDED outside a build -> artifact-changed", verdict()))

        def regenerating() -> int:
            generated.write_text("g3", encoding="utf-8")
            extra.unlink()
            return 0

        _, status = p.record(root, targets, active, roots, regenerating)
        out.append(("generated outputs updated BY the build -> ok", status + ":" + verdict()))

        def rebuild_lib() -> int:
            lib.write_text("lib2", encoding="utf-8")
            return 0

        p.record(root, targets, active, roots, rebuild_lib)
        out.append(("shared lib rebuilt, exe untouched -> ok", verdict()))

        lib.write_text("lib3", encoding="utf-8")
        out.append(("closure artifact replaced outside a build -> artifact-changed", verdict()))

        p.record(root, targets, active, roots, ok_build)
        lib.unlink()
        out.append(("proof exists then lib deleted -> artifact-missing", verdict()))

        def silent_miss() -> int:
            lib.unlink(missing_ok=True)
            return 0

        _, status = p.record(root, targets, active, roots, silent_miss)
        out.append(("builder exit 0 but produces no lib -> attestation failed",
                    "failed" if status.startswith("attestation failed") else status))
        out.append(("no proof after an unattestable build", verdict()))

        def restore() -> int:
            lib.write_text("lib4", encoding="utf-8")
            return 0

        p.record(root, targets, active, roots, restore)
        out.append(("phony target without an artifact does not block", verdict()))

        # A file added after XMake froze its compile graph changes no content, so only a FRESH graph
        # reveals it. The provider hands back a different selection on the second read.
        (root / "src/new.cpp").write_text("new", encoding="utf-8")
        calls = {"n": 0}

        def growing_provider():
            calls["n"] += 1
            if calls["n"] == 1:
                return targets, active, ""
            grown = dict(targets)
            grown["ya-runtime"] = p.Target("ya-runtime", "ya-runtime", "bin/ya-runtime", "binary",
                                           ["src/main.cpp", "src/new.cpp",
                                            "Engine/Shader/Slang/Generated/g.h"], ["ya-rhi"])
            return grown, active, ""

        p.record(root, targets, active, roots, ok_build, graph_provider=growing_provider)
        out.append(("new source member during the build -> no proof", verdict()))

        calls2 = {"n": 0}

        def shifting_config_provider():
            calls2["n"] += 1
            if calls2["n"] == 1:
                return targets, active, ""
            return targets, dict(active, mode="debug"), ""

        p.record(root, targets, active, roots, ok_build, graph_provider=shifting_config_provider)
        out.append(("build-time config change -> no proof", verdict()))

        p.record(root, targets, active, roots, ok_build)
        out.append(("dynamic root without a proof -> no-proof",
                    p.verify(root, targets, active, ["HelloMaterial"])[0]))

        # ---- the output BUNDLE ---------------------------------------------------------------
        # A wasm binary is three files: the .html page targetfile names, the .js loader and the .wasm
        # code. A proof of the page alone would let an edit to the code pass, and a timestamp guard
        # beside it would miss a rewrite that preserves the mtime. These cases are the red/green for
        # that model, and they run where the other proof verdicts run.
        wasm_out = root / "build/wasm"
        wasm_out.mkdir(parents=True, exist_ok=True)
        page = wasm_out / "ya-gl-smoke.html"
        loader = wasm_out / "ya-gl-smoke.js"
        code = wasm_out / "ya-gl-smoke.wasm"

        def write_bundle(page_text: str = "page1", loader_text: str = "loader1",
                         code_text: str = "code1") -> None:
            for path, text in ((page, page_text), (loader, loader_text), (code, code_text)):
                path.write_text(text, encoding="utf-8")

        write_bundle()
        wasm_targets = {"ya-gl-smoke": p.Target("ya-gl-smoke", "ya-gl-smoke.html",
                                                "build/wasm/ya-gl-smoke.html", "binary", [], [])}
        wasm_active = {"plat": "wasm", "arch": "wasm32", "mode": "release"}
        wasm_roots = ["ya-gl-smoke"]

        def wasm_verdict() -> str:
            return p.verify(root, wasm_targets, wasm_active, wasm_roots)[0]

        side = p.required_side_products(wasm_targets["ya-gl-smoke"], wasm_active)
        out.append(("wasm page requires its js and wasm side products",
                    "yes" if side == ["build/wasm/ya-gl-smoke.js", "build/wasm/ya-gl-smoke.wasm"]
                    else "no:" + ",".join(side)))
        out.append(("native binary requires no wasm side product",
                    "yes" if p.required_side_products(targets["ya-runtime"], active) == [] else "no"))

        p.record(root, wasm_targets, wasm_active, wasm_roots, ok_build)
        out.append(("wasm bundle build records a proof", wasm_verdict()))

        p.record(root, wasm_targets, wasm_active, wasm_roots, ok_build)
        out.append(("wasm bundle no-op rebuild -> ok", wasm_verdict()))

        def relink() -> int:
            write_bundle("page2", "loader2", "code2")
            return 0

        p.record(root, wasm_targets, wasm_active, wasm_roots, relink)
        out.append(("wasm relink rewrites the whole bundle -> ok", wasm_verdict()))

        side_stat = code.stat()
        code.write_text("code3", encoding="utf-8")
        os.utime(code, (side_stat.st_atime, side_stat.st_mtime))
        out.append(("wasm side product edited, mtime preserved -> artifact-changed", wasm_verdict()))

        p.record(root, wasm_targets, wasm_active, wasm_roots, ok_build)
        loader.unlink()
        out.append(("wasm side product deleted -> artifact-missing", wasm_verdict()))

        def half_bundle() -> int:
            write_bundle()
            code.unlink()
            return 0

        _, half_status = p.record(root, wasm_targets, wasm_active, wasm_roots, half_bundle)
        out.append(("incomplete wasm bundle at build time -> attestation failed",
                    "failed" if half_status.startswith("attestation failed") else half_status))

        write_bundle()
        p.record(root, wasm_targets, wasm_active, wasm_roots, ok_build)
        out.append(("wasm bundle restored -> ok", wasm_verdict()))

        # A DECLARED side product (a preloaded .data). The target says it writes one; the proof must require it
        # on the platform whose configure carries the declaration, and must not ask for it on a platform that
        # does not. Guessing "there is a .data on disk" instead would be a second rule beside the graph.
        data_targets = {"ya-render-2d-smoke": p.Target("ya-render-2d-smoke", "ya-render-2d-smoke.html",
                                                       "build/wasm/ya-render-2d-smoke.html", "binary",
                                                       [], [], [".data"])}
        data_roots = ["ya-render-2d-smoke"]
        data = wasm_out / "ya-render-2d-smoke.data"

        def written(text: str = "data1") -> None:
            for path, content in ((wasm_out / "ya-render-2d-smoke.html", "page"),
                                  (wasm_out / "ya-render-2d-smoke.js", "loader"),
                                  (wasm_out / "ya-render-2d-smoke.wasm", "code"), (data, text)):
                path.write_text(content, encoding="utf-8")

        written()
        out.append(("a declared .data is required on wasm",
                    "yes" if p.required_side_products(data_targets["ya-render-2d-smoke"], wasm_active)
                    == ["build/wasm/ya-render-2d-smoke.js", "build/wasm/ya-render-2d-smoke.wasm",
                        "build/wasm/ya-render-2d-smoke.data"] else "no"))
        out.append(("a declared .data is NOT required on the host",
                    "yes" if p.required_side_products(data_targets["ya-render-2d-smoke"], active) == []
                    else "no"))

        p.record(root, data_targets, wasm_active, data_roots, ok_build)
        out.append(("declared .data build records a proof",
                    p.verify(root, data_targets, wasm_active, data_roots)[0]))

        data_stat = data.stat()
        data.write_text("data2", encoding="utf-8")
        os.utime(data, ns=(data_stat.st_atime_ns, data_stat.st_mtime_ns))
        out.append(("declared .data edited, mtime preserved -> artifact-changed",
                    p.verify(root, data_targets, wasm_active, data_roots)[0]))

        p.record(root, data_targets, wasm_active, data_roots, ok_build)
        data.unlink()
        out.append(("declared .data deleted -> artifact-missing",
                    p.verify(root, data_targets, wasm_active, data_roots)[0]))

        def no_preload() -> int:
            written()
            data.unlink()
            return 0

        _, missing_status = p.record(root, data_targets, wasm_active, data_roots, no_preload)
        out.append(("build produced no declared .data -> attestation failed",
                    "failed" if missing_status.startswith("attestation failed") else missing_status))

        written()
        p.record(root, data_targets, wasm_active, data_roots, ok_build)
        out.append(("declared .data restored -> ok",
                    p.verify(root, data_targets, wasm_active, data_roots)[0]))
    return out


def self_test() -> int:
    cases = [
        ("real release log, no layer proof", REAL_VULKAN, True, "vulkan", 30, "amber"),
        ("real log + loader INSERT", REAL_VULKAN + "\n" + LOADER_INSERT, True, "vulkan", 30, "green"),
        ("real log + engine Final Layer[i]", REAL_VULKAN + "\n" + ENGINE_LAYER, True, "vulkan", 30,
         "green"),
        ("loaded but not inserted", REAL_VULKAN + "\n" + LOADER_LOAD_ONLY, True, "vulkan", 30, "amber"),
        ("negated insert is not evidence", REAL_VULKAN + "\n" + LOADER_NEGATED, True, "vulkan", 30,
         "amber"),
        ("requested vulkan, started OpenGL", REAL_GL, True, "vulkan", 30, "red"),
        ("requested opengl, started OpenGL", REAL_GL, False, "opengl", 30, "green"),
        ("empty log is not green", "", False, "vulkan", 30, "amber"),
        ("no backend line", "Automation requested graceful shutdown after frame 30", False, "vulkan", 30,
         "amber"),
        ("short run (30 of 60)", REAL_VULKAN, False, "vulkan", 60, "red"),
        ("no frame line", "render backend: Vulkan", False, "vulkan", 30, "amber"),
        ("VMA leak", REAL_VULKAN + "\nVMA Leak: UNFREED ALLOCATION (1234 bytes)", False, "vulkan", 30,
         "red"),
        ("VUID", REAL_VULKAN + "\nValidation Error: [ VUID-VkWriteDescriptorSet-dstArrayElement-00321 ]",
         False, "vulkan", 30, "red"),
        ("engine error", "[Error] Sprite2D: the device refused resource descriptor pool #0", False,
         "vulkan", 30, "red"),
    ]
    failures = 0
    print("self-test: judge() over real and derived logs")
    for name, log, require_layer, backend, frames, want in cases:
        got = judge("selftest", 0, log, require_layer, expect_backend=backend, expect_frames=frames).status
        ok = got == want
        failures += 0 if ok else 1
        print("  [" + ("ok" if ok else "FAIL") + "] " + name + ": expected " + want.upper() + ", got "
              + got.upper())
    stop = judge("selftest", 133, "", False)
    ok = stop.status == "red"
    failures += 0 if ok else 1
    print("  [" + ("ok" if ok else "FAIL") + "] non-zero exit is red: got " + stop.status.upper())

    print("self-test: build proof, real files and a fake builder")
    expected = (
        ("real build definitions are inputs", "yes"),
        ("generated outputs cover include+meta", "yes"),
        ("clean build records a proof", "ok"),
        ("failed build leaves no proof", "no-proof"),
        ("builder raising leaves no proof", "no-proof"),
        ("input changed during the build -> no proof", "no-proof"),
        ("same content, new mtime -> ok", "ok"),
        ("same mtime, changed content -> stale", "inputs-changed"),
        ("Slang source change -> stale", "inputs-changed"),
        ("build definition change -> stale", "inputs-changed"),
        ("generated output changed outside a build -> artifact-changed", "artifact-changed"),
        ("generated file ADDED outside a build -> artifact-changed", "artifact-changed"),
        ("generated outputs updated BY the build -> ok", "ok:ok"),
        ("shared lib rebuilt, exe untouched -> ok", "ok"),
        ("closure artifact replaced outside a build -> artifact-changed", "artifact-changed"),
        ("proof exists then lib deleted -> artifact-missing", "artifact-missing"),
        ("builder exit 0 but produces no lib -> attestation failed", "failed"),
        ("no proof after an unattestable build", "no-proof"),
        ("phony target without an artifact does not block", "ok"),
        ("new source member during the build -> no proof", "no-proof"),
        ("build-time config change -> no proof", "no-proof"),
        ("dynamic root without a proof -> no-proof", "no-proof"),
        ("wasm page requires its js and wasm side products", "yes"),
        ("native binary requires no wasm side product", "yes"),
        ("wasm bundle build records a proof", "ok"),
        ("wasm bundle no-op rebuild -> ok", "ok"),
        ("wasm relink rewrites the whole bundle -> ok", "ok"),
        ("wasm side product edited, mtime preserved -> artifact-changed", "artifact-changed"),
        ("wasm side product deleted -> artifact-missing", "artifact-missing"),
        ("incomplete wasm bundle at build time -> attestation failed", "failed"),
        ("wasm bundle restored -> ok", "ok"),
        ("a declared .data is required on wasm", "yes"),
        ("a declared .data is NOT required on the host", "yes"),
        ("declared .data build records a proof", "ok"),
        ("declared .data edited, mtime preserved -> artifact-changed", "artifact-changed"),
        ("declared .data deleted -> artifact-missing", "artifact-missing"),
        ("build produced no declared .data -> attestation failed", "failed"),
        ("declared .data restored -> ok", "ok"),
    )
    for (name, want), got in zip(expected, proof_cases()):
        ok = got[1] == want
        failures += 0 if ok else 1
        print("  [" + ("ok" if ok else "FAIL") + "] " + name + ": expected " + want.upper() + ", got "
              + got[1].upper())

    saved = os.environ.get("YA_RHI")
    os.environ["YA_RHI"] = "opengl"
    try:
        env_v, _ = backend_env("vulkan")
        ok = env_v.get("YA_RHI") == "vulkan"
    finally:
        if saved is None:
            os.environ.pop("YA_RHI", None)
        else:
            os.environ["YA_RHI"] = saved
    failures += 0 if ok else 1
    print("  [" + ("ok" if ok else "FAIL") + "] ambient YA_RHI=opengl overridden by backend=vulkan")

    total = len(cases) + len(expected) + 2
    print("self-test: " + str(total - failures) + "/" + str(total) + " as expected")
    return EXIT_GREEN if failures == 0 else EXIT_RED


def required_roots(backend: str) -> list[str]:
    """What this run will actually load: runtime, the project package, and the editor library."""
    roots = [RUNTIME_TARGET, PROJECT_ROOT_TARGET]
    if backend == "all":
        roots.append(EDITOR_ROOT_TARGET)
    return roots


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Capability gate (see the module docstring).")
    parser.add_argument("--backend", choices=("vulkan", "opengl", "all"), default="all")
    parser.add_argument("--mode", default=None, help="expected build mode; must match the active config")
    parser.add_argument("--binary", default=None, help="explicit ya-runtime path (must be the active one)")
    parser.add_argument("--self-test", action="store_true", help="exercise every verdict and exit")
    parser.add_argument("--strict", action="store_true", help="treat amber as a failure")
    args = parser.parse_args(argv)
    if args.self_test:
        return self_test()

    def amber(reason: str) -> int:
        print("capability[environment] AMBER: " + reason)
        return EXIT_GREEN if not args.strict else EXIT_AMBER

    proof = _proof()
    targets, active, error = proof.read_graph(ROOT)
    if error:
        return amber(error + " (if this tree is not configured: ./ya cfg)")
    print("capability[config] plat=" + (active.get("plat") or "?") + " arch="
          + (active.get("arch") or "?") + " mode=" + (active.get("mode") or "default")
          + " runtime closure=" + str(len(proof.closure(targets, RUNTIME_TARGET))))

    if args.mode is not None and args.mode != (active.get("mode") or ""):
        return amber("--mode " + args.mode + " does not match the active config (mode="
                     + (active.get("mode") or "default")
                     + "); this gate does not reconfigure or pick another architecture")

    entry = targets.get(RUNTIME_TARGET)
    if entry is None or not entry.targetfile:
        return amber("the build graph has no " + RUNTIME_TARGET + " targetfile")
    # Identity first, existence later: a configured tree whose runtime has not been built yet must
    # still reach the one incremental build below. Requiring the file here would turn a missing
    # artifact into AMBER and skip the only path that can produce it.
    binary = ROOT / entry.targetfile
    if args.binary:
        given = Path(args.binary)
        if given.resolve() != binary.resolve():
            return amber("--binary " + str(given) + " is not the active runtime artifact (" + str(binary)
                         + "); the proof would not describe the binary being judged")

    required = required_roots(args.backend)
    absent = [name for name in required if name not in targets]
    if absent:
        return amber("the build graph does not name required root(s): " + ", ".join(absent))

    status, reason = proof.verify(ROOT, targets, active, required)
    if status != "ok":
        print("capability[proof] " + status.upper() + ": " + reason + " -- rebuilding once via ya_build.py")
        # One wrapper invocation per root: xmake -P takes a single positional target, and each root
        # needs its own proof anyway. First failure stops the pass -- no retry loop.
        for name in required:
            code, output = run([sys.executable, str(BUILD_WRAPPER), name], dict(os.environ), timeout=3600)
            build_log = save_log("build-" + name, output)
            if code != 0:
                tail = ANSI.sub("", output).strip().splitlines()[-1:] or ["no output"]
                print("capability[proof] AMBER: the incremental rebuild of " + name + " failed (exit "
                      + str(code) + "): " + tail[0][:160])
                print("    full build log: " + str(build_log))
                return EXIT_GREEN if not args.strict else EXIT_AMBER
        # Fresh graph after the build: signing with the pre-build graph would attest a selection that
        # may no longer be the one that was compiled. Redo the consistency checks against it.
        targets, active, error = proof.read_graph(ROOT)
        if error:
            return amber("cannot re-read the build graph after the rebuild: " + error)
        if args.mode is not None and args.mode != (active.get("mode") or ""):
            return amber("the rebuild changed the active mode to " + (active.get("mode") or "default"))
        entry = targets.get(RUNTIME_TARGET)
        if entry is None or not entry.targetfile or (ROOT / entry.targetfile).resolve() != binary.resolve():
            return amber("the rebuild changed the active runtime artifact")
        absent = [name for name in required if name not in targets]
        if absent:
            return amber("the rebuild removed required root(s) from the graph: " + ", ".join(absent))
        status, reason = proof.verify(ROOT, targets, active, required)
    if status != "ok":
        if status in ("inputs-changed", "artifact-changed", "artifact-missing"):
            print("capability[proof] STALE: " + reason)
            return EXIT_STALE
        print("capability[proof] AMBER: " + reason)
        return EXIT_GREEN if not args.strict else EXIT_AMBER
    print("capability[proof] ok: " + ", ".join(required) + " attested for this config")
    # Only NOW does the artifact have to exist: a configured tree that had not built it yet was
    # healed above, so a missing file here means the build did not produce it.
    if not binary.is_file():
        return amber("the build ran but produced no runtime artifact at " + str(binary))

    results: list[CheckResult] = []
    if args.backend in ("vulkan", "all"):
        results.append(check(binary, "vulkan", "vulkan", FRAMES_BACKEND))
    if args.backend in ("opengl", "all"):
        results.append(check(binary, "opengl", "opengl", FRAMES_BACKEND))
    if args.backend == "all":
        results.append(check(binary, "editor(vulkan)", "vulkan", FRAMES_EDITOR, editor=True))
    return report(results, args.strict)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
