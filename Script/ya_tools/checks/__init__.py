"""The build-free checks: ONE table that both ./ya lint and ./ya ci execute.

Why a table instead of two loops of script names: the local command and the CI cell used to
be separate lists, so a check added to one was missing from the other, and the two could not
disagree more loudly than by silently covering different code. A row here is data:

    name        stable id, printed in every run
    script      path under Script/ (or ../Design/...)
    arguments   forwarded verbatim
    needs       machine prerequisites; a missing one is ENVIRONMENT, not a failure
    failure     what a non-zero exit MEANS: "regression" (the code is wrong) or "stale"
                (a generated artifact predates its source and must be regenerated)
    fix         one line a reader can act on when it does not pass

That third field is why the summary is not just red/green. Three outcomes look identical in
a terminal and are not: the machine was never prepared, the tree carries generated files that
predate their inputs, or the change broke something. Each row says which one it can produce.
"""

from __future__ import annotations

import dataclasses
import re
import subprocess
import sys
import os
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

from ya_tools import environment
from ya_tools.paths import REPO_ROOT, SCRIPT_DIR
from ya_tools import launch  # the one place this tooling records a child process

PASSED = "pass"
STALE = "stale"
FAILED = "failed"
ENVIRONMENT = "environment"


@dataclasses.dataclass(frozen=True)
class Check:
    """One row: what to run, what it needs, and what a bad exit code means."""

    name: str
    script: str
    arguments: tuple[str, ...] = ()
    needs: tuple[str, ...] = ()
    failure: str = "regression"
    fix: str = ""
    cwd: str = "root"
    #: What the row can judge, which is also where it runs (see `_derive_kind`):
    #:   tree      the whole tree must be consistent (fast; edit-time and CI)
    #:   freshness a generated artifact predates its source (fast; edit-time and CI)
    #:   suite     the tooling's own tests and probes (slow; `./ya ci`, never per commit)
    kind: str = "tree"
    #: (exit code, verdict, why) for a check whose non-zero exits do NOT all mean the same
    #: thing. Codes absent from this list fall back to `failure`. A row that maps codes is
    #: consuming the check's own result instead of flattening it into "red".
    verdicts: tuple[tuple[int, str, str], ...] = ()


def _require_python_env() -> tuple[bool, str, str]:
    interpreter = environment.project_env_python()
    if not interpreter.is_file():
        return False, "the locked Python environment is missing", "./ya setup"
    if not environment.module_available("ya_tools"):
        return False, "the environment does not have this checkout's packages installed", "./ya setup"
    return True, "", ""


def _require_visual_group() -> tuple[bool, str, str]:
    """The RPG static validation reads screenshots through PIL; that group is optional on purpose.

    A machine without the visual extra can build and run the engine, so the row must say "this
    machine is not prepared for THIS question" instead of reporting a test failure.
    """
    for group in environment.GROUPS:
        if group.extra != "visual":
            continue
        absent = [module for module in group.modules if not environment.module_available(module)]
        if absent:
            return (False, "the visual group is not installed (missing " + ", ".join(absent) + ")",
                    f"uv sync --locked --extra {group.extra}    (or ./ya setup, which installs every group)")
    return True, "", ""


def _require_compile_db() -> tuple[bool, str, str]:
    # The wasm probe reads the host compile flags out of the database. Without one it has
    # nothing to compare against -- an unprepared checkout, not a broken change.
    if not (REPO_ROOT / "compile_commands.json").is_file():
        return False, "this checkout has no compile_commands.json", "./ya cfg"
    return True, "", ""


def _require_xmake_config() -> tuple[bool, str, str]:
    # A check that judges the configured build graph cannot answer on a tree that was never
    # configured. Saying so is the honest verdict; treating it as a code failure sends the
    # reader looking for a bug that is not there.
    if not (REPO_ROOT / ".xmake").is_dir():
        return False, "this checkout has no xmake configuration", "./ya cfg"
    return True, "", ""


PREREQUISITES = {
    "python-env": _require_python_env,
    "xmake-config": _require_xmake_config,
    "compile-db": _require_compile_db,
    "visual": _require_visual_group,
}


#: A row is a suite when its SCRIPT says so: the tooling's own unit and integration tests are
#: named `test_*` or `*_selftest`. That rule is the classification -- not a second list of
#: names to keep in sync, which is what the first version of this table got wrong.
SUITE_PATTERN = re.compile(r"(?:^|/)(?:test_[^/]*|[^/]*_selftest)\.py$")


#: Rows whose script is the tool's own selftest but whose name does not say so. Named here
#: because "this script is a test" is a fact about the script, and a row that lies about it
#: would silently land in the edit-time stage.
SUITE_OVERRIDES = frozenset({"worktree-selftest", "image-diff-selftest", "bundle-tool-selftest"})

#: Rows that judge this machine's state (a worktree slot, a built binary) rather than source.
AUDIT_OVERRIDES = frozenset({"worktree-state", "asset-fields", "capture-scenes"})


def _derive_kind(script: str, failure: str, needs: tuple[str, ...]) -> str:
    """Which stage judges this row. Derived so a new row cannot be silently mis-staged.

    Order matters. A row that needs a configured build (xmake, a compile database, a
    display) is an AUDIT: it judges this machine's state, and repairing it is not an edit.
    Only then does "generated artifact is stale", and finally tree consistency, apply.
    """
    if SUITE_PATTERN.search(script):
        return "suite"
    if any(need != "python-env" for need in needs):
        return "audit"
    if failure == "stale":
        return "freshness"
    return "tree"


def _row(name: str, script: str, *arguments: str, needs: tuple[str, ...] = (), failure: str = "regression",
         fix: str = "", cwd: str = "root", verdicts: tuple[tuple[int, str, str], ...] = (),
         kind: str | None = None) -> Check:
    # Every row runs in the locked environment, so every row needs it: the checks import
    # ya_tools.paths, and a bare interpreter would be a second, drifting notion of where this
    # checkout is. A missing environment is therefore ENV for the whole table, with one fix.
    merged = ("python-env",) + tuple(need for need in needs if need != "python-env")
    if kind is None:
        kind = _derive_kind(script, failure, merged)
        if name in SUITE_OVERRIDES:
            kind = "suite"
        elif name in AUDIT_OVERRIDES:
            kind = "audit"
    return Check(name, script, arguments, merged, failure, fix, cwd, kind, verdicts)


#: Order matters only for reading: cheap source scans first, the slow ones (a compile probe
#: that may refresh a database) last, so a typo fails in the first second.
CHECKS: tuple[Check, ...] = (
    # Judges the table itself: every row is classified, and the classification's two escapes
    # cannot rot. A new row that would silently land in the wrong stage fails here first.
    _row("lint-registry", "ya_tools/checks/check_lint_registry.py"),
    _row("docs-index", "ya_tools/checks/ya_agent_docs_lint.py"),
    _row("docs-index-selftest", "ya_tools/checks/test_agent_docs_lint.py"),
    # The automation-method catalog mirrors AppAutomationControlService.cpp. Nothing else reads that
    # table, so a rename lands in the document unnoticed and a reader follows a name the engine does
    # not register -- or never learns a method exists. Both directions fail here.
    _row("agent-symbol-refs", "ya_tools/checks/check_agent_symbol_refs.py"),
    _row("agent-symbol-refs-selftest", "ya_tools/checks/check_agent_symbol_refs.py", "--self-test"),
    # The repository is published; the recovery branch is not. A tracked document that cites
    # it has to be deleted before the push, and deleting records is how the last round was
    # lost -- so new citations fail here and records live outside the repository instead.
    _row("record-provenance", "ya_tools/checks/check_record_provenance.py"),
    _row("record-provenance-selftest", "ya_tools/checks/check_record_provenance.py", "self-test"),
    _row("commit-gate-selftest", "ya_tools/checks/test_agent_commit_gate.py"),
    # The hook's counter-example RULES judged on the working tree: same table, same scanner,
    # so the refusal appears while editing instead of only when the commit is attempted.
    _row("commit-gate", "ya_tools/checks/ya_agent_commit_gate.py", "--worktree"),
    # "从纠正到规则" produced candidates that nothing kept: three shapes sat unenforced for weeks
    # with no record of anyone judging them. The judgement is now a document with a fixed shape,
    # and this row is the exit code that keeps it from rotting as "still proposed".
    _row("lint-candidates-settled", "ya_tools/checks/check_lint_candidates_settled.py"),
    _row("lint-candidates-settled-selftest", "ya_tools/checks/check_lint_candidates_settled.py",
         "--self-test"),
    # A host-specific absolute path names the machine that wrote the line and runs nowhere else;
    # the unpushed history carried it in twelve Verified lines. Commands name ${workspace_root}/${home}
    # and say the platform, and recorded logs/baselines keep their bytes under an allowlist.
    _row("absolute-paths", "ya_tools/checks/check_absolute_paths.py"),
    _row("absolute-paths-selftest", "ya_tools/checks/check_absolute_paths.py", "--self-test"),
    # `./ya shot` counts repeating log lines on every run; the normalising is what makes
    # "60 identical messages" and "one message with 60 frame numbers" the same finding.
    # Explicitly a static row: it touches no build tree and finishes in milliseconds, so it
    # belongs in the stage a commit runs rather than the one someone remembers to run.
    _row("shot-log-census-selftest", "ya_tools/checks/test_shot_log_census.py", kind="tree"),
    _row("run-log", "ya_tools/checks/check_run_log.py"),
    # A process-wide selection a test changes and never restores does not fail the case that
    # leaked it -- it fails a case in another suite, where it reads as a rendering defect
    # (c9746819f left the tier on `compatible`). The leak is a shape, so it is judged as one.
    _row("test-global-state", "ya_tools/checks/check_test_global_state.py"),
    _row("test-global-state-selftest", "ya_tools/checks/check_test_global_state.py", "--self-test"),
    _row("editor-locale", "ya_tools/checks/editor_locale_lint.py"),
    _row("paths-windows-safe", "ya_tools/checks/path_lint.py"),
    # x86 intrinsics compile on the Intel machine that introduced them and fail
    # on Apple Silicon; the guard has to name the architecture, not the compiler.
    _row("arch-boundary", "ya_tools/checks/check_arch_boundary.py"),
    _row("arch-boundary-selftest", "ya_tools/checks/check_arch_boundary.py", "--self-test"),
    # OS-only headers and calls must stay inside a platform branch or the Os
    # seam. This is the coarser sibling of arch-boundary: it catches the
    # missing guard, not a wrong behavior on a platform where the call exists.
    _row("platform-boundary", "ya_tools/checks/check_platform_boundary.py"),
    _row("platform-boundary-selftest", "ya_tools/checks/check_platform_boundary.py", "--self-test"),
    _row("ignored-source", "ya_tools/checks/ignored_source_lint.py"),
    _row("no-shell-scripts", "ya_tools/checks/check_no_shell_scripts.py"),
    # os.kill(pid, 0) reads as a liveness probe and is a console broadcast on Windows:
    # signals 0 and 1 become GenerateConsoleCtrlEvent(CTRL_C_EVENT/CTRL_BREAK_EVENT, pid),
    # which is how a tool call killed the dsh turn that ran it. The one legal probe is
    # ya_tools/processes.py, and the selftest row keeps this gate able to go red.
    _row("windows-console", "ya_tools/checks/check_windows_console.py"),
    _row("windows-console-selftest", "ya_tools/checks/check_windows_console.py", "--self-test"),
    _row("python-syntax", "ya_tools/checks/ya_python_syntax_lint.py"),
    _row("launch-record", "ya_tools/checks/check_launch_record.py"),
    # A renderable image has one name (RENDER-AUTH-02). The deleted parallel wrapper is not
    # coming back: any `RenderTexture` mention under Engine/Source fails, exemptions are empty,
    # and the checker's red half is a row of its own because a vocabulary gate that cannot go
    # red would pass a tree that still names the type it exists to keep deleted.
    _row("render-resource-vocabulary", "ya_tools/checks/check_render_resource_vocabulary.py"),
    _row("render-resource-vocabulary-selftest", "ya_tools/checks/check_render_resource_vocabulary.py",
         "--self-test"),
    _row("empty-guards", "ya_tools/checks/check_empty_guards.py"),
    # Paths here are not strings: a mount spelling, a working-root relative path and a
    # packaged path all resolve differently. A raw stream or create_directories skips
    # that resolution, so application code has to go through the VirtualFileSystem.
    _row("vfs-file-io", "ya_tools/checks/check_vfs_file_io.py"),
    # The colour stream is vertically reversed, and a pass that records its own
    # viewport silently opts out of that: the draw lands in the other half and the
    # rest keeps the clear value, which shows up as a seam and nothing else.
    _row("render-viewport", "ya_tools/checks/check_render_viewport.py"),
    _row("lock-selftest", "agent/ya_lock_selftest.py"),
    _row("worktree-selftest", "agent/ya_worktree.py", "selftest"),
    # This one judges THIS machine's checkout state (submodule anchors, stale slots), so its
    # failure is a state to repair, not a code defect to fix.
    _row("worktree-state", "agent/ya_worktree.py", "check", failure="stale",
         fix="uv run --python 3.12 python Script/agent/ya_worktree.py check  # then repair --path <wt>"),
    # A projection matrix carries handedness and depth range. GLM defaults to the OpenGL-era
    # -1..1 while the pipelines are built for 0..1, so a direct glm::ortho compiles and silently
    # disagrees with the rest of the tree (the editor Ortho XY screen was black for exactly this).
    _row("clip-space", "ya_tools/checks/check_clip_space.py"),
    _row("clip-space-selftest", "ya_tools/checks/check_clip_space.py", "--self-test"),
    _row("include-case", "ya_tools/checks/check_include_case.py"),
    _row("include-case-selftest", "ya_tools/checks/check_include_case.py", "--self-test"),
    _row("module-list", "ya_tools/checks/check_module_list.py", needs=("xmake-config",)),
    _row("capture-scenes", "ya_tools/checks/check_capture_scenes.py"),
    # The shipped layouts are content, so this row is the only thing that reads them before
    # the editor does. Its selftest is a row of its own because a layout checker that cannot
    # go red would happily pass a document with a monitor name in it.
    _row("layout-documents", "ya_tools/checks/check_layout_documents.py", failure="stale",
         fix="open the editor, arrange the docks, and copy Engine/Saved/Layout/Editor/Workspace.json"
             " over Engine/Config/Layout/Editor/Workspace.json with the machine fields removed"),
    _row("layout-documents-selftest", "ya_tools/checks/check_layout_documents.py", "--selftest"),
    _row("macro-prefix", "ya_tools/checks/check_macro_prefix.py"),
    # A callback is a std::function behind a named using. A raw function pointer cannot capture, so
    # the owning object has to be threaded through by hand, and a diagnostic prints a parameter list
    # where a name belongs. C-ABI seams and filled contract tables are allowlisted per symbol; its
    # selftest is a row of its own because a gate that cannot go red is not a gate.
    _row("function-pointer", "ya_tools/checks/check_function_pointer.py"),
    _row("function-pointer-selftest", "ya_tools/checks/check_function_pointer.py", "--self-test"),
    _row("indexed-texture-cache", "ya_tools/checks/check_indexed_texture_cache.py", failure="stale",
         fix="xmake ya-shader  # the table is generated by the bake, not edited by hand"),
    # Content gate over the shipped documents: it loads every tracked asset through ya-testing and
    # reports fields the reflection registry no longer has. Needs a FRESH binary, so "no binary /
    # stale binary / nothing tracked" is exit 2 -> ENV, never a finding.
    _row("asset-fields", "ya_tools/checks/check_asset_fields.py",
         verdicts=((2, ENVIRONMENT, "the audit needs a ya-testing built from this source tree"),),
         fix="./ya b ya-testing  # then rerun; a stale binary would judge a field that no longer exists"),
    _row("static-one-image", "ya_tools/checks/ya_agent_static_lint.py", "--strict"),
    # A namespace-scope or function-local-static container of smart pointers has
    # process lifetime. The popup overlay's retired queue was exactly that: one
    # window's open() advanced another window's generation, and the cleanup was
    # not a safe point. This row judges owning globals, not every singleton.
    _row("global-owners", "ya_tools/checks/check_global_owners.py", "--strict"),
    _row("global-owners-selftest", "ya_tools/checks/check_global_owners.py", "--self-test"),
    # The exported surface: a mutable inline static or an exception without a key function is one
    # copy per image in a release build, and the copies do not coalesce. Its selftest is a row of
    # its own because a checker that cannot go red is not a checker.
    _row("image-state", "ya_tools/checks/check_image_state.py", "--strict"),
    _row("image-state-selftest", "ya_tools/checks/check_image_state.py", "--self-test"),
    # Hiding is the default, so every visible symbol is a deliberate annotation. This row
    # compares each image's own symbols with a committed table in BOTH directions, and counts
    # (never judges) the third-party symbols the static packages drag in. Its selftest is a row
    # of its own: a gate that can only show green has not been shown to work.
    _row("export-contract", "ya_tools/checks/check_export_contract.py"),
    _row("export-contract-selftest", "ya_tools/checks/check_export_contract.py", "--self-test"),
    # A binding a shader stage reads must be visible to that stage in the set layout.
    # The failure mode is silent and platform-dependent (MoltenVK tolerated what the
    # Windows Vulkan driver answered with zeroes), so it cannot be caught by reading the
    # diff: the layout and the shader are in different files and neither is wrong alone.
    # Exit 2 means the scanners stopped matching the code -- distinct from a clean run.
    _row("descriptor-stages", "ya_tools/checks/check_descriptor_stages.py"),
    _row("descriptor-stages-selftest", "ya_tools/checks/check_descriptor_stages.py", "--self-test"),
    _row("design-tokens", "../Design/regen.py", "--check", failure="stale",
         fix="uv run --python 3.12 python Design/regen.py"),
    # The probe reports two different non-zero results and this row must not flatten them: 2 is
    # "refused to measure this database" (stale or foreign configure), 1 is "measured a
    # difference against the baseline" -- which a mismatched configure produces identically to a
    # real reduction. Neither is a code regression, so neither is counted as one; reconciling the
    # baseline (or the mode) is a deliberate act by whoever owns the wasm gate.
    _row("compile-probe", "../Engine/Test/Integration/wasm/compile_probe.py", "--gate", "--refresh",
         needs=("xmake-config", "compile-db"),
         verdicts=(
             (2, ENVIRONMENT, "the probe refused to measure this compile database (stale or foreign configure)"),
             (1, STALE, "measured against the baseline: a mismatched configure and a real reduction look the same here, "
                        "so reconcile the baseline deliberately -- never to hide a reduction"),
         ),
         fix="compile_probe names every count that moved; if the configure is on purpose, regenerate the baseline "
             "with --all-cpu --update-baseline in the same commit that moved it"),
    _row("compile-probe-stale", "../Engine/Test/Integration/wasm/test_compile_probe_stale.py"),
    _row("capability-gate-selftest", "../Engine/Test/Integration/capability_gate.py", "--self-test"),
    _row("shader-source", "ya_tools/checks/ya_agent_shader_lint.py", "--strict"),
    # The scan alone cannot tell a rule that still matches the sources from one that stopped
    # matching them: this checker's own fixture kept asserting a symbol four renames out of date and
    # stayed red without anyone seeing it. The self-test is the row that would have caught that.
    _row("shader-source-selftest", "ya_tools/checks/ya_agent_shader_lint.py", "--self-test"),
    # Generated headers are build products, so a stale one is a state to repair, not a
    # code defect: the row replays the file lists the build itself recorded, so it
    # cannot disagree with the build about membership (a glob did, and reported files
    # no profile generates).
    _row("shader-headers", "ya_tools/checks/check_shader_headers.py", failure="stale",
         fix="./ya b ya-rhi  # the prepare step regenerates every header the build records"),
    _row("shader-headers-selftest", "ya_tools/checks/check_shader_headers.py", "--self-test"),
    _row("reflected-enum-text", "ya_tools/checks/check_reflected_enum_text.py",
         fix="read the name from the registry (ya::reflection::enumText); a published-format exception needs an enum-text-waiver comment"),
    _row("reflected-enum-text-selftest", "ya_tools/checks/check_reflected_enum_text.py", "--self-test"),
    # The screenshot reader and the diff decide whether a rendered change is visible, so their
    # known-good/known-bad pairs are a gate too: a diff that cannot see a patch it should see is
    # worse than none, because nobody questions a green.
    _row("image-diff-selftest", "ya_tools/image_diff.py", "--self-test"),
    # The regression pair tool produces the artifacts acceptance is judged on: a side-by-side a
    # person can read, an amplified diff, native-resolution crops, and retention. Its self-test is
    # the known-good/known-bad pair -- identical images must stay green and a patch must go red at
    # the right box -- plus the retention direction (fresh survives, stale goes).
    _row("visual-regression-selftest", "ya_tools/visual_regression.py", "self-test",
         needs=("python-env", "visual")),
    _row("bundle-tool-selftest", "ya_tools/package/bundle.py", "--self-test"),
    # The package tool's own regressions are a unittest module that ran NOWHERE before: not in
    # the CI matrix, not in a test target. It imports the Script-root module next to it, so it
    # runs from Script/ like a developer would.
    # From the REPO ROOT: the project descriptors resolve their relative paths against the
    # working directory. Running it from Script/ (as a developer would) resolves them twice.
    _row("web-package-test", "ya_tools/package/test_package.py", needs=("python-env",)),
    # RPG's static validation: documents, locale, script stubs and the pointer-driver
    # regressions. It needs no window and no GPU (the windowed groups are separate), which is
    # exactly what makes it a gate instead of an opt-in suite.
    _row("rpg-validation", "../Example/2DRpgPrototype/Tests/Automation/ci_rpg_tests.py", "validation",
         "--no-notices", needs=("visual",)),
    # The build service's own regressions (fake xmake, real lease, ~12s, no configure, no GPU,
    # no network): one build entry, a proof written only on success with unmoved inputs, and a
    # lease whose re-entry and hand-over do not deadlock. Same argument as lock-selftest -- every
    # build goes through that service, so its bookkeeping is worth a second of the gate.
    # The file lands with the build line (refactor/script-build); until it is in THIS checkout the
    # row fails, which is the point: a registered check whose script is absent must never be a
    # silent pass.
    _row("control-rpc", "ya_tools/control/test_rpc.py"),
    _row("control-ports", "ya_tools/control/test_ports.py"),
    _row("control-instances", "ya_tools/control/test_instances.py"),
    _row("control-session", "ya_tools/control/test_session.py"),
    _row("control-adapters", "ya_tools/control/test_adapters.py"),
    _row("control-launch", "ya_tools/control/test_launch.py"),
    _row("build-selftest", "ya_tools/build/test_build.py", needs=("python-env",)),
    # The -j budget arrives from build/jobs.py on every build, and the branch that matters is the
    # one for a machine already swapping: it used to ADD two jobs there. Pure arithmetic over
    # injected numbers, so it costs a second and not a minute of the gate.
    _row("build-jobs-test", "ya_tools/build/test_jobs.py", needs=("python-env",)),
    # -j bounds the compiler count and nothing bounds what one compiler commits, so the
    # ceiling that does is checked for the thing that makes it a ceiling: an allocation
    # past it must FAIL. A limit that constructs and enforces nothing would still print
    # "commit ceiling 96 GiB" in every build log.
    _row("build-limits-selftest", "ya_tools/build/limits.py", "--self-test",
         needs=("python-env",)),
    # The jitter verdict decides whether a shadow edge hops or merely travels, and a
    # verdict stuck on "smooth" would make a crawling tree look fixed. Its known-good
    # and known-bad pairs are therefore a gate: a steady pan must stay green, an
    # alternating hop must go red, and a missing floor must refuse rather than pass.
    # numpy comes from the optional visual group, not from the base environment: without it the
    # row reported a REGRESSION ("FAIL") for a checkout that simply has no screenshot metrics
    # installed. Declaring the group makes it "could not run here" plus the fix command, which is
    # the truth; a red that lies is worse than no red at all.
    _row("shadow-jitter-verdict", "ya_tools/diagnostics/shadow/test_jitter_verdict.py",
         needs=("python-env", "visual")),
    # "Which asset type is this file" belongs to the type that owns the format
    # (AssetTypeDesc::extensions); a call-site copy is what let the editor's texture list
    # drift from TextureRef (dds/ktx/ktx2 read as unknown files). The selftest row is the
    # proof the rule can go red: a checker nobody has seen fail is a green light with no bulb.
    _row("asset-type-extensions", "ya_tools/checks/check_asset_extensions.py"),
    _row("asset-type-extensions-selftest", "ya_tools/checks/check_asset_extensions.py", "--self-test"),
    # Only a *static-lifetime* object's destructor runs from `__cxa_finalize`, after the logger's
    # statics may be gone; two such lines turned a fully green suite into SIGABRT. A local or heap
    # object may log on its way out, so the row asks about static storage, not about destructors.
    # A portable public header must not include a vendor SDK header: `RHI/Shader.h` carried
    # spirv-cross in its interface, so every descriptor read compiled the cross-compiler and the
    # RHI could not drop the dependency. `Backend/<name>/0_include` is that backend's own interface
    # and stays out of scope.
    _row("public-header-boundaries", "ya_tools/checks/check_public_header_boundaries.py"),
    _row("public-header-boundaries-selftest", "ya_tools/checks/check_public_header_boundaries.py", "--self-test"),
    # The connection seam owns the socket library: asio lives in one TU under Framework/Network,
    # and every caller names Network/IConnection.h. An include added elsewhere compiles on the
    # machine that added it and spreads the dependency silently, so the tree scans for it.
    _row("network-transport-isolation", "ya_tools/checks/check_network_transport_isolation.py"),
    _row("network-transport-isolation-selftest", "ya_tools/checks/check_network_transport_isolation.py",
         "--self-test"),
    _row("destructor-logging", "ya_tools/checks/check_destructor_logging.py"),
    _row("destructor-logging-selftest", "ya_tools/checks/check_destructor_logging.py", "--self-test"),
    # Shutdown order is only observable with a device: every frame can be right while the exit
    # aborts, and which backend ran decides whether it is seen at all. Needs a built runtime, so
    # it is an audit row (./ya ci) and never a per-commit one.
    _row("runtime-teardown", "ya_tools/checks/check_runtime_teardown.py",
         needs=("compile-db",), kind="audit",
         fix="./ya b ya-runtime, then fix the teardown order the report names"),
    _row("runtime-teardown-selftest", "ya_tools/checks/check_runtime_teardown.py", "--self-test"),
    # A frame nobody measured is the failure mode this row exists for: the GL lane's four-corner
    # sample called a blank capture "drawn". The capture is real and the assertion measures the
    # frame's own regions, so it is an audit row -- it needs a built GL runtime and a display.
    _row("gl-frame-pixels", "ya_tools/checks/check_gl_frame_pixels.py",
         needs=("compile-db",), kind="audit",
         fix="./ya b ya-runtime with GL enabled, then look at the frame the report keeps"),
    _row("gl-frame-pixels-selftest", "ya_tools/checks/check_gl_frame_pixels.py", "--self-test"),
)


def _verdict(check: Check, code: int) -> tuple[str, str]:
    """The row's own reading of an exit code: PASS, or a verdict plus the sentence to print."""
    if code == 0:
        return PASSED, ""
    for wanted, status, why in check.verdicts:
        if code == wanted:
            return status, why
    return (STALE if check.failure == "stale" else FAILED), ""


def _interpreter(check: Check) -> str:
    """The interpreter every row runs in: the locked environment, never a bare PATH python."""
    return str(environment.project_env_python())


def _command(check: Check, script: Path) -> list[str]:
    """Rows that live inside the installed package run as MODULES, not as file paths.

    A file path puts its own directory on sys.path and the package is not importable from there;
    `-m ya_tools.checks.<name>` runs it the way it is installed, from any working directory.
    """
    if check.script.startswith("ya_tools/"):
        module = check.script[: -len(".py")].replace("/", ".")
        return [_interpreter(check), "-m", module, *check.arguments]
    return [_interpreter(check), str(script), *check.arguments]


def _unmet(check: Check) -> tuple[bool, str, str]:
    for need in check.needs:
        ok, reason, fix = PREREQUISITES[need]()
        if not ok:
            return False, reason, fix
    return True, "", ""


def _run_one(item: tuple[Check, bool, str, str]) -> tuple[Check, str, str, float, str]:
    """Run one row, independent of every other: the unit of the parallel phase."""
    row, ready, reason, fix = item
    began  = time.time()
    script = SCRIPT_DIR / row.script
    if not script.is_file():
        # A registered check whose script is gone is a failure, not a skip: a deleted test
        # that still exits 0 is the one outcome a gate must never produce.
        return row, FAILED, f"no such script: {row.script}", 0.0, ""
    if not ready:
        return row, ENVIRONMENT, f"{reason}; run: {fix}", 0.0, ""
    cwd = SCRIPT_DIR if row.cwd == "Script" else REPO_ROOT
    result = launch.probe(_command(row, script), cwd=cwd, check=False)
    status, why = _verdict(row, result.returncode)
    # A failing row is printed in full: the reader is mid-commit, and a truncated tail either
    # hides the finding or shows only the check's own trailer. Passing rows print nothing, so
    # the cost is paid exactly where it buys something.
    output = ""
    if status != PASSED:
        output = (result.stdout or "").strip()
        if (result.stderr or "").strip():
            output = (output + "\n" + result.stderr.strip()).strip()
    return row, status, why, time.time() - began, output


def _print_row(row: Check, status: str, why: str, elapsed: float, index: int,
               total: int, quiet: bool = False, tail: str = "") -> None:
    label = {"pass": "PASS", "stale": "STALE", "failed": "FAIL", "environment": "ENV"}[status]
    # PASS rows are the summary's job and STALE rows are the gate's "known:" lines; printing
    # them twice is the noise that made a nine-second gate look like a failure cascade.
    if quiet and status in (PASSED, STALE):
        return
    print(f"[check] {index:>2}/{total} {row.name:<22} {label:<8} {elapsed:.1f}s", flush=True)
    if why:
        print(f"[check] {'':<6} {'':<22}          {why}", flush=True)
    if status != PASSED and row.fix:
        print(f"[check] {'':<6} {'':<22}          fix: {row.fix}", flush=True)
    if status != PASSED and tail:
        for line in tail.splitlines():
            print(f"[check] {'':<6} {'':<22}          {line}", flush=True)


#: "static" is what a person or an agent runs while working: everything that judges the tree
#: as it is. "all" adds the tooling's own test suites, which are tests and belong to ./ya ci
#: and the test targets -- running them under the name "lint" is why a 45-row table could not
#: be finished in the time a commit is worth.
STATIC_KINDS = ("tree", "freshness")

#: Debt this workflow tolerates for a while: a row that is red on a clean tree, with the person
#: who owns it and the date it must be gone. The gate refuses a NEW red, refuses an entry that
#: no longer reproduces (a stale list never shrinks), and refuses an entry past its date.
#:
#: An entry is a promise with a deadline, not an excuse: "owner" is a named person, and the
#: expiry is what stops this table from becoming the wall of permanent reds it replaced.
KNOWN_RED: dict[str, tuple[str, str, str]] = {}


def _gate_verdict(outcomes: dict[str, tuple[Check, str, str, float, str]], started: float) -> int:
    """Judge a run the way a commit gate must: by what THIS change made worse.

    A gate that fails on the tree's existing state is skipped within a week (the repository has
    that scar: a hook nobody could satisfy, and a check that stayed red until nobody read it).
    So the comparison is against KNOWN_RED rather than against green: new reds block, listed
    reds pass with their owner printed, and a listed row that has turned green blocks until its
    entry is deleted.
    """
    today = _today()
    blocking: list[str] = []
    warnings: list[str] = []
    for name, (row, status, why, elapsed, tail) in sorted(outcomes.items()):
        entry = KNOWN_RED.get(name)
        if status == PASSED:
            if entry is not None:
                blocking.append(f"{name} passes now: delete its KNOWN_RED entry ({entry[0]})")
            continue
        if status == ENVIRONMENT:
            warnings.append(f"{name}: cannot run here ({why})")
            continue
        if status == STALE:
            # Regenerating is an action, not an edit, and a missing generator is not a defect in
            # the change under test. Reported, never blocking.
            warnings.append(f"{name}: stale artifact ({row.fix or 'regenerate'})")
            continue
        if entry is None:
            detail = (why or "failed") + (f" (fix: {row.fix})" if row.fix else "")
            if tail:
                detail = detail + "\n" + tail.replace("\n", "\n      ")
            blocking.append(f"{name}: {detail}\n      re-run: ./ya lint --only {name}")
            continue
        owner, reason, expires = entry
        if expires < today:
            blocking.append(f"{name}: KNOWN_RED expired on {expires} (owner {owner}: {reason})")
        else:
            warnings.append(f"{name}: known red until {expires} (owner {owner}: {reason})")

    for line in warnings:
        print(f"[gate] known: {line}")
    for line in blocking:
        print(f"[gate] refused: {line}")
    total = time.time() - started
    if blocking:
        print(f"[gate] {len(blocking)} blocking finding(s) in {total:.1f}s; "
              "the tree's existing reds are listed above, new ones are not")
        return 1
    # The counts are the one thing a clean run should say: how much was actually judged, and
    # what state it is in. A bare "ok" leaves the reader guessing whether 23 rows or 1 ran.
    counts = {status: sum(1 for _, seen, _, _, _ in outcomes.values() if seen == status)
              for status in (PASSED, STALE, FAILED, ENVIRONMENT)}
    print(f"[gate] ok ({total:.1f}s): {len(outcomes)} rows, {counts[PASSED]} passed, "
          f"{counts[STALE]} stale, {counts[FAILED]} failed")
    return 0


def _today() -> str:
    return time.strftime("%Y-%m-%d")


def run(selection: list[str] | None = None, *, list_only: bool = False,
        stage: str = "all", jobs: int | None = None, gate: bool = False,
        quiet: bool | None = None) -> int:
    """Run the table and summarise three ways: pass / stale / failed / environment.

    Rows are independent processes, so they run concurrently: the checks that touch the
    build tree run one at a time first (xmake holds a project lock), then everything else
    in a pool. `tier` narrows the table to the source scans a commit can afford.
    """
    if quiet is None:
        quiet = gate
    launch.set_announce(not quiet)
    rows = [row for row in CHECKS if not selection or row.name in selection]
    if stage != "all":
        rows = [row for row in rows if row.kind in STATIC_KINDS]
    if selection and len(rows) != len(selection):
        unknown = sorted(set(selection) - {row.name for row in rows})
        print("[checks] unknown check(s): " + ", ".join(unknown), file=sys.stderr)
        print("[checks] --list shows every name", file=sys.stderr)
        return 2
    if list_only:
        for row in rows:
            needs = ", ".join(row.needs) or "-"
            print(f"{row.name:<22} needs:{needs:<14} {row.failure:<11} {row.kind:<10} {row.script}")
        return 0

    started = time.time()
    index_of = {row.name: index for index, row in enumerate(rows, start=1)}
    prepared = [(row, *_unmet(row)) for row in rows]

    # xmake takes a project lock, and a check that refreshes the compile database rewrites a
    # file another may read: those stay serial. Everything else overlaps.
    BUILD_NEEDS = {"xmake-config", "compile-db"}
    serial   = [item for item in prepared if BUILD_NEEDS & set(item[0].needs)]
    parallel = [item for item in prepared if not BUILD_NEEDS & set(item[0].needs)]

    outcomes: dict[str, tuple[Check, str, str, float, str]] = {}
    workers = jobs if jobs is not None else min(8, max(1, (os.cpu_count() or 2)))

    def record(row: Check, status: str, why: str, elapsed: float, tail: str = "") -> None:
        outcomes[row.name] = (row, status, why, elapsed, tail)
        _print_row(row, status, why, elapsed, index_of[row.name], len(rows), quiet, tail)

    if len(parallel) <= 1 or workers <= 1:
        for item in serial + parallel:
            record(*_run_one(item))
    else:
        # The build-tree chain and the source scans do not touch each other, so the chain
        # runs in this thread while the pool works: on this machine the chain (11 s) hides
        # behind the slowest scan (17 s) instead of adding to it.
        with ThreadPoolExecutor(max_workers=min(workers, len(parallel))) as pool:
            pending = [pool.submit(_run_one, item) for item in parallel]
            for item in serial:
                record(*_run_one(item))
            for future in as_completed(pending):
                record(*future.result())

    if gate:
        return _gate_verdict(outcomes, started)

    counts = {status: sum(1 for _, seen, _, _, _ in outcomes.values() if seen == status)
              for status in (PASSED, STALE, FAILED, ENVIRONMENT)}
    total = time.time() - started
    print(f"[checks] {counts[PASSED]} passed, {counts[STALE]} stale, {counts[FAILED]} failed, "
          f"{counts[ENVIRONMENT]} could not run here ({total:.1f}s)")
    if counts[STALE]:
        # Only say this when the run actually produced a STALE verdict: printing it next to a
        # plain failure is how "regenerate something" becomes the reader's first idea about a
        # genuine regression.
        print("[checks] a STALE row means a generated artifact predates its source: regenerate it,"
              " do not edit the artifact")
    if counts[FAILED] or counts[STALE]:
        return 1
    if counts[ENVIRONMENT]:
        print("[checks] nothing is broken, but this machine cannot answer every row yet")
        return 2
    return 0
