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
import subprocess
import sys
import time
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


def _row(name: str, script: str, *arguments: str, needs: tuple[str, ...] = (), failure: str = "regression",
         fix: str = "", cwd: str = "root", verdicts: tuple[tuple[int, str, str], ...] = ()) -> Check:
    # Every row runs in the locked environment, so every row needs it: the checks import
    # ya_tools.paths, and a bare interpreter would be a second, drifting notion of where this
    # checkout is. A missing environment is therefore ENV for the whole table, with one fix.
    merged = ("python-env",) + tuple(need for need in needs if need != "python-env")
    return Check(name, script, arguments, merged, failure, fix, cwd, verdicts)


#: Order matters only for reading: cheap source scans first, the slow ones (a compile probe
#: that may refresh a database) last, so a typo fails in the first second.
CHECKS: tuple[Check, ...] = (
    _row("docs-index", "ya_tools/checks/ya_agent_docs_lint.py"),
    _row("docs-index-selftest", "ya_tools/checks/test_agent_docs_lint.py"),
    _row("commit-gate-selftest", "ya_tools/checks/test_agent_commit_gate.py"),
    _row("editor-locale", "ya_tools/checks/editor_locale_lint.py"),
    _row("paths-windows-safe", "ya_tools/checks/path_lint.py"),
    _row("ignored-source", "ya_tools/checks/ignored_source_lint.py"),
    _row("no-shell-scripts", "ya_tools/checks/check_no_shell_scripts.py"),
    _row("python-syntax", "ya_tools/checks/ya_python_syntax_lint.py"),
    _row("launch-record", "ya_tools/checks/check_launch_record.py"),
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
    _row("include-case", "ya_tools/checks/check_include_case.py"),
    _row("module-list", "ya_tools/checks/check_module_list.py", needs=("xmake-config",)),
    _row("capture-scenes", "ya_tools/checks/check_capture_scenes.py"),
    _row("layout-documents", "ya_tools/checks/check_layout_documents.py", failure="stale",
         fix="uv run --python 3.12 python Example/2DRpgPrototype/Tools/ui_format.py"),
    _row("macro-prefix", "ya_tools/checks/check_macro_prefix.py"),
    _row("indexed-texture-cache", "ya_tools/checks/check_indexed_texture_cache.py", failure="stale",
         fix="xmake ya-shader  # the table is generated by the bake, not edited by hand"),
    # Content gate over the shipped documents: it loads every tracked asset through ya-testing and
    # reports fields the reflection registry no longer has. Needs a FRESH binary, so "no binary /
    # stale binary / nothing tracked" is exit 2 -> ENV, never a finding.
    _row("asset-fields", "ya_tools/checks/check_asset_fields.py",
         verdicts=((2, ENVIRONMENT, "the audit needs a ya-testing built from this source tree"),),
         fix="./ya b ya-testing  # then rerun; a stale binary would judge a field that no longer exists"),
    _row("static-one-image", "ya_tools/checks/ya_agent_static_lint.py", "--strict"),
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
    # The jitter verdict decides whether a shadow edge hops or merely travels, and a
    # verdict stuck on "smooth" would make a crawling tree look fixed. Its known-good
    # and known-bad pairs are therefore a gate: a steady pan must stay green, an
    # alternating hop must go red, and a missing floor must refuse rather than pass.
    _row("shadow-jitter-verdict", "ya_tools/diagnostics/shadow/test_jitter_verdict.py", needs=("python-env",)),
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


def run(selection: list[str] | None = None, *, list_only: bool = False) -> int:
    """Run the table and summarise three ways: pass / stale / failed / environment."""
    rows = [row for row in CHECKS if not selection or row.name in selection]
    if selection and len(rows) != len(selection):
        unknown = sorted(set(selection) - {row.name for row in rows})
        print("[checks] unknown check(s): " + ", ".join(unknown), file=sys.stderr)
        print("[checks] --list shows every name", file=sys.stderr)
        return 2
    if list_only:
        for row in rows:
            needs = ", ".join(row.needs) or "-"
            print(f"{row.name:<22} needs:{needs:<14} {row.failure:<11} {row.script}")
        return 0

    started = time.time()
    outcomes: list[tuple[Check, str, str, float]] = []
    for index, row in enumerate(rows, start=1):
        ready, reason, fix = _unmet(row)
        began = time.time()
        script = SCRIPT_DIR / row.script
        if not script.is_file():
            # A registered check whose script is gone is a failure, not a skip: a deleted test
            # that still exits 0 is the one outcome a gate must never produce.
            outcomes.append((row, FAILED, f"no such script: {row.script}", 0.0))
            print(f"[check] {index:>2}/{len(rows)} {row.name:<22} FAIL     missing {row.script}")
            continue
        if not ready:
            outcomes.append((row, ENVIRONMENT, f"{reason}; run: {fix}", 0.0))
            print(f"[check] {index:>2}/{len(rows)} {row.name:<22} ENV      {reason} (run: {fix})")
            continue
        cwd = SCRIPT_DIR if row.cwd == "Script" else REPO_ROOT
        command = _command(row, script)
        result = launch.probe(command, cwd=cwd, check=False)
        elapsed = time.time() - began
        status, why = _verdict(row, result.returncode)
        outcomes.append((row, status, why, elapsed))
        label = {"pass": "PASS", "stale": "STALE", "failed": "FAIL", "environment": "ENV"}[status]
        print(f"[check] {index:>2}/{len(rows)} {row.name:<22} {label:<8} {elapsed:.1f}s")
        if why:
            print(f"[check] {'':<6} {'':<22}          {why}")
        if status != PASSED and row.fix:
            print(f"[check] {'':<6} {'':<22}          fix: {row.fix}")

    counts = {status: sum(1 for _, seen, _, _ in outcomes if seen == status)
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
