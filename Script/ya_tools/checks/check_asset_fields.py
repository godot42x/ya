#!/usr/bin/env python3
"""Every tracked scene / UI / tileset document must load without a dead field.

What this stops: a property leaves a component (or a widget), the asset that still carries it keeps loading, and the
loader warns once and drops the value. Nothing turns red -- only the documents a resave baseline tracks are ever
loaded in a test -- so the rest of Example/ rots unseen. Dialogue.yaui.json carried three dead UIImage fields that
way, and HelloMaterial's shadow scene carried five dead skybox/camera fields.

The audit itself lives in the engine test (Engine/Test/Source/Core/ReflectionAssetFieldAuditTest.cpp): it loads every
document through the loader that owns its format and counts what ReflectionSerializer reports as
"Property '<type>.<field>' not found". The rule is deliberately the loader's own words rather than a property table
re-derived here: a second schema would drift from the reflection one, and the loader is the thing whose opinion
matters.

This gate is the driver, and it owns three things the audit alone cannot:

1. THE SET IS WHAT GIT TRACKS. A document that exists only in someone's working tree can turn the gate red on that
   machine and nowhere else. A red nobody can reproduce is worse than no red, so untracked documents are listed as a
   note and not judged.
2. THE BINARY MUST POSTDATE WHAT IT JUDGES. The reflection registry is compiled into ya-testing, so an older binary
   answers "that field is fine" about a field that has since been removed: a silent false green. A binary older than
   the newest ENGINE SOURCE is refused as "environment not ready" instead of passing; assets are excluded because
   passing.
3. The two findings stay apart: this gate counts Property-not-found (asset rot); Class-not-found is a
   reflection-registry gap with its own task.

--self-test proves all three: a tracked dead field is reported with file and name, an untracked one is listed without
failing, and a binary with an older mtime is refused instead of answered.

Run from anywhere:
    uv run --python 3.12 python -m ya_tools.checks.check_asset_fields
    uv run --python 3.12 python -m ya_tools.checks.check_asset_fields --self-test
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from ya_tools.paths import REPO_ROOT, SCRIPT_DIR  # the one path authority

#: This checkout is not prepared for the question (no binary, stale binary, nothing tracked):
#: exit 2, the same code every other check uses for "cannot answer here". A finding stays 1.
ENVIRONMENT_EXIT = 2

ROOT = REPO_ROOT
sys.path.insert(0, str(SCRIPT_DIR))

from ya_cli.xmake import build_subprocess_env  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process

FILTER = "ReflectionAssetFieldAudit.*"
SUMMARY = re.compile(r"asset field audit: (\d+) not found across (\d+) documents under (.+)")
AUDIT_ROOTS = ("Example", "Engine/Content")
SUFFIXES = (".scene.json", ".yaui.json", ".yatileset.json")
# What the binary is compiled from. The reflection registry -- the thing that decides whether a field is known --
# lives in these, so a binary older than any of them can answer "that field is fine" about a field that has since
# been removed.
SOURCE_ROOTS = ("Engine/Source", "Engine/Plugins", "Engine/Shader")
SOURCE_SUFFIXES = (".h", ".hpp", ".cpp", ".cc", ".mm", ".slang")

# A panel with one property no type declares. Everything else is what the loader needs to accept the document, so the
# only finding the audit can report is the invented one.
SELF_TEST_DOCUMENT = {
    "version": 2,
    "typeId": "engine.panel",
    "fields": {"__base__": {"UIElement": {"_name": "SelfTest"}}, "__deadFieldFromSelfTest": 1},
    "children": [],
    "childSlots": [],
}
SELF_TEST_FIELD = "__deadFieldFromSelfTest"


def find_testing_binary() -> Path | None:
    """The newest built ya-testing, or None when this checkout has never built one."""
    candidates = [
        path
        for path in (ROOT / "build").rglob("ya-testing*")
        if path.is_file() and path.name in ("ya-testing", "ya-testing.exe") and os.access(path, os.X_OK)
    ]
    if not candidates:
        return None
    return max(candidates, key=lambda path: path.stat().st_mtime)


def git_ls_files(root: Path, *args: str) -> list[str]:
    """Repo-relative paths git reports for the audit roots, or [] outside a repository."""
    result = launch.run(
        ["git", "-C", str(root), "ls-files", "-z", *args, "--", *AUDIT_ROOTS],
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        return []
    return [entry for entry in result.stdout.split("\0") if entry and entry.endswith(SUFFIXES)]


def tracked_documents(root: Path) -> list[str]:
    return git_ls_files(root)


def untracked_documents(root: Path) -> list[str]:
    return git_ls_files(root, "--others", "--exclude-standard")


def newest(root: Path, paths: list[str]) -> tuple[float, str]:
    """(mtime, path) of the newest of the given repo-relative paths."""
    newest_stamp, newest_path = 0.0, ""
    for relative in paths:
        try:
            stamp = (root / relative).stat().st_mtime
        except OSError:
            continue
        if stamp > newest_stamp:
            newest_stamp, newest_path = stamp, relative
    return newest_stamp, newest_path


def newest_source(root: Path) -> tuple[float, str]:
    """Newest engine source file, repo-relative."""
    newest_stamp, newest_path = 0.0, ""
    for directory in SOURCE_ROOTS:
        base = root / directory
        if not base.is_dir():
            continue
        for path in base.rglob("*"):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            try:
                stamp = path.stat().st_mtime
            except OSError:
                continue
            if stamp > newest_stamp:
                newest_stamp, newest_path = stamp, str(path.relative_to(root))
    return newest_stamp, newest_path


def artifact_stamp(binary: Path) -> tuple[float, str]:
    """Newest mtime of what the binary actually runs: itself plus the shared libraries beside it.

    The reflection registry is compiled into the engine, and a shared-linkage build puts that
    engine in a library next to the test executable: editing a reflected type relinks the
    library, not the already-correct executable. Judging freshness by the executable alone
    reports "stale" forever on such a build.
    """
    stamp, name = binary.stat().st_mtime, binary.name
    for suffix in (".dll", ".dylib", ".so"):
        for library in binary.parent.glob("*" + suffix):
            try:
                current = library.stat().st_mtime
            except OSError:
                continue
            if current > stamp:
                stamp, name = current, library.name
    return stamp, name


def run_audit(binary: Path, root: Path, manifest: Path | None = None) -> subprocess.CompletedProcess:
    env = build_subprocess_env()
    env["YA_DESKTOP_NOTICE"] = "0"
    env["YA_ASSET_AUDIT_ROOT"] = str(root)
    if manifest is None:
        env.pop("YA_ASSET_AUDIT_MANIFEST", None)
    else:
        env["YA_ASSET_AUDIT_MANIFEST"] = str(manifest)
    return launch.run(
        [str(binary), f"--gtest_filter={FILTER}"],
        cwd=ROOT,
        text=True,
        capture_output=True,
        env=env,
        timeout=600,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Load every tracked asset and report dead fields")
    parser.add_argument("--self-test", action="store_true", help="prove the audit goes red on a scratch document")
    parser.add_argument("--binary", help="ya-testing to run (default: newest under build/)")
    parser.add_argument("--root", help="checkout to audit (default: this one)")
    parser.add_argument("--skip-freshness", action="store_true", help="do not refuse a stale binary (diagnostics only)")
    args = parser.parse_args()

    binary = Path(args.binary) if args.binary else find_testing_binary()
    if binary is None:
        # Environment, not a finding: a checkout that never built ya-testing has nothing to audit with, and
        # pretending it passed would be the gate lying.
        print("asset field audit: environment not ready -- no ya-testing under build/; run ./ya b ya-testing")
        return ENVIRONMENT_EXIT

    if args.self_test:
        return self_test(binary)

    root = Path(args.root).resolve() if args.root else ROOT

    # The set is what git tracks: a document that only exists in someone's working tree can red this machine and
    # nowhere else, and a red nobody can reproduce is worse than no red.
    documents = tracked_documents(root)
    if not documents:
        print(f"asset field audit: environment not ready -- git tracks no auditable document under {root}")
        return ENVIRONMENT_EXIT

    if not args.skip_freshness:
        # Source only: assets are read at run time, so an asset edited after the build is still judged
        # correctly by it. Including them refused every asset-only change -- a relink nothing needed leaves the
        # binary older than the document it can read perfectly well -- and taught people to ignore the refusal.
        stamp, stamp_path = newest_source(root)
        artifact_time, artifact_name = artifact_stamp(binary)
        if stamp > 0.0 and artifact_time < stamp:
            # The registry is compiled into the binary: an older one judges a field that no longer exists as valid
            # and the run looks green for the wrong reason.
            print(
                f"asset field audit: environment not ready -- stale binary, rebuild: "
                f"{binary} ({artifact_name}) is older than {stamp_path}; run ./ya b ya-testing"
            )
            return ENVIRONMENT_EXIT

    for untracked in untracked_documents(root):
        # Listed, not judged: nothing here is reproducible from a clean checkout.
        print(f"note: untracked document not audited: {untracked}")

    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as handle:
        handle.write("\n".join(documents) + "\n")
        manifest = Path(handle.name)
    try:
        result = run_audit(binary, root, manifest)
    finally:
        manifest.unlink(missing_ok=True)

    output = result.stdout + result.stderr
    match = SUMMARY.search(output)
    if match is None:
        print("asset field audit: the audit printed no summary line; it did not run to completion")
        print(output[-4000:])
        return 1
    missing, audited = int(match.group(1)), int(match.group(2))
    if missing or result.returncode != 0:
        findings = [line for line in output.splitlines() if "' not found" in line or "Failure" in line]
        for line in findings[:60]:
            print(line.strip())
        if len(findings) > 60:
            print(f"... {len(findings) - 60} more")
        print(
            f"asset field audit: {missing} dead field(s) across {audited} tracked documents -- fix the asset, not the "
            "component"
        )
        return 1
    print(f"asset field audit: 0 not found across {audited} tracked documents under {match.group(3)}")
    return 0


def run_gate(binary: Path, root: Path) -> tuple[int, str]:
    """Run this script the way a user does, against a given root: (exit code, output)."""
    result = launch.run(
        [sys.executable, str(Path(__file__).resolve()), "--root", str(root), "--binary", str(binary)],
        text=True,
        capture_output=True,
        cwd=ROOT,
        env=build_subprocess_env(),
    )
    return result.returncode, result.stdout + result.stderr


def self_test(binary: Path) -> int:
    """A gate that has never been seen to fail is a gate nobody trusts.

    Three cases, each a way this gate could lie: a tracked dead field must be reported with file and name, an
    untracked one must be listed without failing the run, and a binary older than what it judges must refuse to
    answer instead of answering green.
    """
    with tempfile.TemporaryDirectory(prefix="ya-asset-fields-") as directory:
        root = Path(directory)
        document = root / "Example" / "Content" / "UI" / "SelfTest.yaui.json"
        document.parent.mkdir(parents=True)
        document.write_text(json.dumps(SELF_TEST_DOCUMENT, indent=2), encoding="utf-8")
        # A clean document, so case 2 has a tracked set to audit while the dirty one is untracked: "no tracked
        # documents" would be a different refusal.
        clean = root / "Example" / "Content" / "UI" / "Clean.yaui.json"
        clean_document = json.loads(json.dumps(SELF_TEST_DOCUMENT))
        del clean_document["fields"][SELF_TEST_FIELD]
        clean.write_text(json.dumps(clean_document, indent=2), encoding="utf-8")
        launch.run(["git", "-C", str(root), "init", "-q"], check=True)
        # Older than the binary, so freshness is not what the first two cases measure. Both documents, not just the
        # dirty one: a scratch file written "now" would make every case stale and the freshness rule would mask what
        # the case measures.
        old = binary.stat().st_mtime - 3600
        os.utime(document, (old, old))
        os.utime(clean, (old, old))
        relative = str(document.relative_to(root))
        clean_relative = str(clean.relative_to(root))

        problems: list[str] = []

        # 1. tracked + dirty -> red, naming file and field
        launch.run(["git", "-C", str(root), "add", "--", relative], check=True)
        code, output = run_gate(binary, root)
        if code == 0:
            problems.append("a tracked document with an undeclared field went unreported")
        if SELF_TEST_FIELD not in output:
            problems.append("the finding does not name the field: " + SELF_TEST_FIELD)
        if "SelfTest.yaui.json" not in output:
            problems.append("the finding does not name the file: SelfTest.yaui.json")

        # 2. untracked + dirty -> green, but the file is listed. The clean document becomes the tracked set first:
        # "no tracked documents" would be a different refusal, not the one this case measures.
        launch.run(["git", "-C", str(root), "rm", "--cached", "-q", "--", relative], check=True)
        launch.run(["git", "-C", str(root), "add", "--", clean_relative], check=True)
        code, output = run_gate(binary, root)
        if code != 0:
            problems.append("an untracked document reddened the run: " + output.strip().splitlines()[-1:][0])
        if "SelfTest.yaui.json" not in output:
            problems.append("an untracked document was not listed as a note")

        # 3. binary older than what it judges -> refused as environment, never answered green
        # A real binary with an older mtime: an empty file would fail as "did not run", which is a different
        # refusal than the freshness rule this case measures.
        stale = root / "stale-binary"
        stale.write_bytes(binary.read_bytes())
        stale.chmod(0o755)
        # The freshness rule compares against compiled source, so the scratch root needs one: the registry
        # lives in engine source, and a binary older than it cannot answer about the fields it defines.
        source = root / "Engine" / "Source" / "probe.cpp"
        source.parent.mkdir(parents=True)
        source.write_text("// probe\n", encoding="utf-8")
        stale_stamp = old - 3600  # strictly older than the source it would judge
        os.utime(stale, (stale_stamp, stale_stamp))
        code, output = run_gate(stale, root)
        if code == 0:
            problems.append("a stale binary answered instead of refusing")
        if "environment not ready" not in output:
            problems.append("the stale-binary refusal does not say 'environment not ready'")

        for problem in problems:
            print(f"self-test: {problem}")
        if problems:
            return 1
        print("self-test: 3/3 as expected (tracked red names file+field, untracked listed, stale binary refused)")
        return 0


if __name__ == "__main__":
    sys.exit(main())
