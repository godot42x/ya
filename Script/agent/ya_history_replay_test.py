#!/usr/bin/env python3
"""Bidirectional selftest for ya_history_replay.py (read-only).

The suite proves the classifier in both directions:
  known-good  correct paths/commits must produce the expected class;
  known-bad   wrong expectations and corrupted reports must be rejected.

It also exercises the hard refusals required by the policy:
  invalid revision, non-ancestor range, merge commits, empty commits,
  invalid paths, unknown diff status, and under-claiming verification.

Nothing outside /tmp is written; the real report is never modified here.
Run with:
    uv run --python 3.12 python Script/agent/ya_history_replay_test.py
"""

from __future__ import annotations

import importlib.util
import json
import os
import re
import sys
import tempfile

# Keep the worktree clean: the classifier is imported for the selftest and must
# not leave a __pycache__ entry behind.
sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
SCRIPT_DIR = os.path.dirname(HERE)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from ya_tools import launch  # noqa: E402  (after sys.path: a script, not a package)

MODULE_PATH = os.path.join(HERE, "ya_history_replay.py")
BASE = "039570590228cb9f3df35fc00e6334e67c5d77e7"
TIP = "6b1a5d987c3eb321fac75e99aa43c649f194c6ca"


def load_module():
    spec = importlib.util.spec_from_file_location("ya_history_replay", MODULE_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Checker:
    def __init__(self):
        self.passed = 0
        self.failed = []

    def check(self, condition, label):
        if condition:
            self.passed += 1
            print("PASS %s" % label)
        else:
            self.failed.append(label)
            print("FAIL %s" % label)

    def report(self):
        print("")
        print("=" * 72)
        print("passed=%d failed=%d" % (self.passed, len(self.failed)))
        if self.failed:
            for label in self.failed:
                print("  FAILED: %s" % label)
            return 1
        print("ALL SELFTESTS PASSED")
        return 0


def run_cli(*args, cwd=REPO):
    return launch.probe([sys.executable, MODULE_PATH, *args], cwd=cwd)


def git(repo, *args, check=True):
    proc = launch.probe(["git", *args], cwd=repo)
    if check and proc.returncode != 0:
        raise RuntimeError("git %s failed: %s" % (" ".join(args), proc.stderr))
    return proc


# --- unit: known-good -----------------------------------------------------

def test_known_good(module, check):
    def classify(paths, subject=""):
        return module.classify(paths, subject)

    cases = [
        (
            ["Example/HelloMaterial/Content/Scenes/Example.scene.json"],
            "[scene] change example lighting",
            "manual-review",
            "material example authoring requires manual review",
        ),
        (
            ["Engine/Source/Framework/Render/Render3D/0_include/Render3D/Material/MaterialDescPool.h"],
            "",
            "manual-review",
            "0_include/**/Material is manual-review",
        ),
        (
            ["Engine/Source/Framework/Resource/Core/AssetIndex.cpp"],
            "",
            "manual-review",
            "Resource module is manual-review",
        ),
        (
            ["Engine/Content/Locale/editor.zh.json"],
            "",
            "manual-review",
            "Engine/Content asset data is manual-review",
        ),
        (
            ["Engine/Shader/Slang/DeferredRender/LightPass.slang"],
            "",
            "manual-review",
            "material shader boundary is manual-review",
        ),
        (
            ["Engine/Test/Source/Integration/HelloMaterialSceneUiTest.cpp"],
            "",
            "manual-review",
            "material test is manual-review",
        ),
        (
            ["Engine/Source/Framework/Render/Render3D/Component/2D/BillboardComponent.cpp"],
            "[material] the billboard publishes the author's sampling choice",
            "manual-review",
            "asset/material subject signal is manual-review",
        ),
        (
            [".agents/plan/rpg-prototype/plan.md"],
            "[rpg-tactics] plan: fold in feedback",
            "fold-docs",
            "plan markdown is fold-docs",
        ),
        (
            [".agents/skills/history-rewrite/SKILL.md"],
            "[agent] record the history rewrite procedure",
            "fold-docs",
            "skill doc is fold-docs",
        ),
        (
            [".agents/plan/asset-pipeline/contracts.md"],
            "[asset] framework contracts",
            "fold-docs",
            "asset-pipeline contract is fold-docs",
        ),
        (
            ["Design/check_token_wiring.py"],
            "[docs] record the token gate",
            "replay-candidate",
            "Design/*.py is not documentation",
        ),
        (
            ["Design/mock/design-remove.svg", "Design/regen.py"],
            "[docs] regenerate mocks",
            "replay-candidate",
            "Design assets+code are not documentation",
        ),
        (
            [".agents/plan/tray-host/slang-optional.patch"],
            "[plan] keep the rejected patch",
            "replay-candidate",
            "plan patch artifact is not documentation",
        ),
        (
            [".agents/plan/rpg-prototype/plan.md",
             "Engine/Source/Framework/Core/Base.cpp"],
            "[rpg] land the plan with code",
            "replay-candidate",
            "mixed plan+code keeps the code class",
        ),
        (
            ["Example/2DRpgPrototype/Content/Scenes/Camp.scene.json"],
            "[rpg-tactics] F1 camp hub",
            "replay-candidate",
            "Example demo content is not the engine asset pipeline",
        ),
    ]
    for paths, subject, expected, label in cases:
        result = classify(paths, subject)
        check.check(result["class"] == expected, label)

    skills = classify([".agents/skills/history-rewrite/SKILL.md"], "[agent] skill")
    check.check(skills["review_required"] is True, "skill fold is review-required")
    check.check(skills["fold_hint"] == "skills", "skill fold hint is skills")
    contracts = classify([".agents/plan/asset-pipeline/contracts.md"], "[asset] contracts")
    check.check(
        contracts["fold_hint"] == "asset-pipeline-contract",
        "asset-pipeline fold hint is explicit",
    )
    check.check(
        contracts["review_required"] is True,
        "asset-pipeline contract fold is review-required",
    )
    material = classify(
        ["Engine/Source/Framework/Render/Render3D/0_include/Render3D/Material/MaterialDescPool.h"]
    )
    check.check(
        any(reason["rule"] == "include-material" for reason in material["reasons"]),
        "include-material rule is recorded as the reason",
    )
    subject_case = classify(
        ["Engine/Source/Framework/Render/Render3D/Component/2D/BillboardComponent.cpp"],
        "[material] billboard",
    )
    check.check(
        any(reason["rule"] == "subject-asset-material"
            for reason in subject_case["reasons"]),
        "subject rule is recorded as the reason",
    )


# --- unit: known-bad ------------------------------------------------------

def test_known_bad(module, check):
    material_paths = [
        "Engine/Source/Framework/Render/Render3D/0_include/Render3D/Material/MaterialDescPool.h"
    ]
    check.check(
        module.classify(material_paths, "")["class"] != "fold-docs",
        "known-bad: material path must not be fold-docs",
    )
    check.check(
        module.classify([".agents/plan/x/plan.md"], "")["class"] != "replay-candidate",
        "known-bad: pure plan markdown must not be replay-candidate",
    )
    check.check(
        module.classify(["Design/regen.py"], "")["class"] != "fold-docs",
        "known-bad: Design python must not be fold-docs",
    )
    check.check(
        module.classify(
            ["Engine/Source/Framework/Render/Render3D/Component/2D/BillboardComponent.cpp"],
            "[material] billboard",
        )["class"] != "replay-candidate",
        "known-bad: material subject must not be replay-candidate",
    )

    invalid_paths = ["/abs/path.cpp", "../escape.cpp", "a/../d.cpp",
                     "back\\slash.cpp", "ctrl\x01char.cpp", ""]
    for path in invalid_paths:
        try:
            module.classify([path], "")
        except module.ReplayError:
            check.check(True, "known-bad: invalid path rejected: %r" % path)
        else:
            check.check(False, "known-bad: invalid path accepted: %r" % path)

    try:
        module.parse_name_status_z("X\0path\0", "deadbeef")
    except module.ReplayError:
        check.check(True, "known-bad: unknown diff status rejected")
    else:
        check.check(False, "known-bad: unknown diff status accepted")

    for status in ("R100\0old.py\0new.md\0", "C075\0a.py\0b.md\0"):
        try:
            module.parse_name_status_z(status, "deadbeef")
        except module.ReplayError as exc:
            check.check(
                "rename" in str(exc) or "copy" in str(exc),
                "known-bad: rename/copy status rejected: %r"
                % status.split("\0")[0],
            )
        else:
            check.check(False, "known-bad: rename/copy accepted: %r" % status)
    # Renames are loaded as delete+add, so a code file cannot hide behind a
    # docs-only path list.
    check.check(
        module.classify(["legacy/code.py", "docs/new.md"], "")["class"]
        != "fold-docs",
        "known-bad: delete+add rename pair with code is not fold-docs",
    )
    check.check(
        module.classify(["docs/new.md"], "")["class"] == "fold-docs",
        "known-good: the doc half alone is fold-docs",
    )

    try:
        module.split_range("not-a-range")
    except module.ReplayError:
        check.check(True, "known-bad: malformed range rejected")
    else:
        check.check(False, "known-bad: malformed range accepted")


# --- integration: real range ---------------------------------------------

def test_real_range(module, check):
    report = module.build_report(REPO, BASE, TIP, "new-main")
    check.check(report["schema_version"] == "history-replay-report/1",
                "report schema version")
    check.check(report["provisional"] is True, "report is provisional")
    check.check(report["counts"]["total"] == 843, "range has 843 commits")
    check.check(report["counts"]["drop"] == 0, "no commit is dropped")
    check.check(report["drop_candidates"] == [], "drop_candidates is empty")
    check.check(report["review_state"]["reviewed_commits"] == 0,
                "no commit is claimed reviewed")
    check.check(report["review_state"]["replayed_commits"] == 0,
                "no commit is claimed replayed")
    check.check(len(report["commits"]) == 843, "every commit has a record")
    check.check(
        all(record["paths"] and record["path_count"] == len(record["paths"])
            for record in report["commits"]),
        "every record has its full path list",
    )
    check.check(
        all(record["reasons"] for record in report["commits"]),
        "every record has a reason",
    )
    check.check(
        all(isinstance(record.get("asset_paths"), list)
            for record in report["commits"]),
        "every record carries an asset_paths list",
    )
    check.check(
        all(record["asset_paths"] == [] or record["class"] == "manual-review"
            for record in report["commits"]),
        "only manual-review records carry asset paths",
    )
    legacy = report["counts_legacy"]
    check.check(
        legacy["replayable"] + legacy["docs-only"]
        + legacy["mixed-asset-material"] + legacy["asset-material-only"]
        == 843,
        "legacy-vocabulary counts sum to the range total",
    )
    check.check(
        all(record["review_state"] == "unreviewed"
            for record in report["commits"]),
        "every record is explicitly unreviewed",
    )
    replay = [r["commit"] for r in report["commits"]
              if r["class"] == "replay-candidate"]
    flat = [c for batch in report["replay_batches"] for c in batch]
    check.check(flat == replay, "batches list replay candidates in history order")
    check.check(
        all(1 <= len(batch) <= 8 for batch in report["replay_batches"]),
        "batches are at most 8 commits",
    )
    check.check(
        report["replay_batches_meta"]["execution_queue"] is False,
        "batches are not an execution queue",
    )

    by_commit = {record["commit"][:10]: record for record in report["commits"]}
    if len(by_commit) != len(report["commits"]):
        raise AssertionError("commit prefix collision in the audit range")

    def expect(commit_prefix, class_name, label, rule=None):
        record = by_commit[commit_prefix]
        check.check(record["class"] == class_name, label)
        if rule:
            check.check(
                any(reason["rule"] == rule for reason in record["reasons"]),
                label + " (rule %s)" % rule,
            )

    expect("97b6d64ec9", "manual-review", "97b6d64 is manual-review",
           "include-material")
    expect("e2ee4a6566", "manual-review", "e2ee4a is manual-review",
           "subject-asset-material")
    record = by_commit["440df4c9a3"]
    check.check(record["class"] == "manual-review", "440df4c9 is manual-review")
    check.check(
        any(reason["rule"] in ("material-identifier", "resource-material-test")
            for reason in record["reasons"]),
        "440df4c9 material test rule is recorded",
    )
    # Renderer "resource set" files are not the Resource asset module.
    expect("9d08c91ff9", "replay-candidate",
           "render FrameResource rename stays replay-candidate")
    expect("19cbe8703a", "replay-candidate",
           "skinning/FrameResources stays replay-candidate")
    expect("b5ac15542e", "manual-review",
           "build commit touching ResourceImport asset tests stays manual-review")
    expect("1b6a182d81", "manual-review", "1b6a182d is manual-review")
    expect("36a8009a48", "manual-review", "36a8009a is manual-review")
    expect("704c0e591a", "manual-review", "704c0e59 is manual-review")
    expect("189adae8fd", "replay-candidate", "189adae8 is replay-candidate")
    expect("05c045c8b0", "replay-candidate", "05c045c8 is replay-candidate")
    expect("a6da968d15", "fold-docs", "a6da968d is fold-docs")
    expect("ef8fdddb52", "fold-docs", "ef8fdddb is fold-docs")
    expect("120777a0d6", "fold-docs", "120777a0 is fold-docs")
    expect("99c181462f", "fold-docs", "99c18146 is fold-docs")
    expect("6df98e49f8", "replay-candidate", "6df98e49 (Design code) is replay-candidate")
    expect("053d9c41b1", "replay-candidate", "053d9c41 (Design code) is replay-candidate")
    expect("5b24923fc9", "replay-candidate", "5b24923 (Design code) is replay-candidate")
    expect("62c50cdb87", "replay-candidate", "62c50cdb (patch) is replay-candidate")
    expect("498dbfa392", "bootstrap-source", "498dbfa3 is bootstrap-source")

    check.check(by_commit["498dbfa392"]["recovery"] == "bootstrap-source",
                "bootstrap source recovery label")
    check.check(by_commit["35c76e6b39"]["recovery"] == "partial-hunks-selected",
                "35c76e6b is partial-hunks-selected")
    check.check(by_commit["1a63da7f07"]["recovery"] == "partial-hunks-selected",
                "1a63da7f is partial-hunks-selected")
    check.check(by_commit["faed8efb0c"]["recovery"] == "partial-hunks-selected",
                "faed8efb (docs-linter only) is partial-hunks-selected")
    check.check(
        all("renamed_from" not in record for record in report["commits"]),
        "no pseudo rename field in records",
    )

    commands = report["git_commands"]
    check.check(
        len(commands) == report["counts"]["total"] + 6,
        "one real diff-tree command per commit plus six core commands",
    )
    check.check(
        all(command.startswith("git ") for command in commands),
        "every recorded command is a real git argv",
    )
    check.check(
        not any("<" in command or ">" in command for command in commands),
        "actual commands contain no template placeholders",
    )
    check.check(
        any(re.search(r"\b[0-9a-f]{40}\b", command) for command in commands),
        "actual commands carry full commit ids",
    )
    check.check(
        any("diff-tree" in command and "-r -z" in command for command in commands),
        "diff-tree evidence is the real executed command",
    )
    check.check(
        not any(" -M" in command for command in commands),
        "rename detection is not enabled in the executed commands",
    )
    check.check(
        sum(row["count"] for row in report["git_commands_summary"])
        == len(commands),
        "command summary covers every executed command",
    )
    check.check(
        any("diff-tree" in row["template"]
            for row in report["git_commands_summary"]),
        "summary names the diff-tree evidence command",
    )
    check.check(by_commit["189adae8fd"]["recovery"] == "none",
                "ordinary replay candidate is not marked recovered")
    check.check(by_commit["ef8fdddb52"]["fold_hint"] == "asset-pipeline-contract",
                "asset-pipeline contract has explicit fold hint")
    check.check(by_commit["120777a0d6"]["fold_hint"] == "skills",
                "skill commit has skills fold hint")
    check.check(by_commit["a6da968d15"]["disposition"] == "fold",
                "fold-docs carries fold disposition (never drop)")

    # No record may claim a completed review/replay/restore state.
    forbidden = {"reviewed", "replayed", "restored", "approved", "restored"}
    bad = [
        record["commit"] for record in report["commits"]
        if record.get("review_state") in forbidden
        or record.get("class") in forbidden
        or record.get("disposition") in forbidden
        or record.get("recovery") in forbidden
    ]
    check.check(not bad, "no structured field claims reviewed/replayed/restored")
    return report


def test_report_mutations(module, check, report):
    """Corrupted reports must be rejected by validate_report (known-bad)."""
    import copy

    def expect_error(mutate, label):
        candidate = copy.deepcopy(report)
        mutate(candidate)
        try:
            module.validate_report(candidate, None)
        except module.ReplayError:
            check.check(True, "mutation rejected: %s" % label)
        else:
            check.check(False, "mutation accepted: %s" % label)

    expect_error(lambda r: r["drop_candidates"].append({"commit": "x"}),
                 "docs dropped")
    expect_error(lambda r: r["counts"].__setitem__("total", 1), "count mismatch")
    expect_error(
        lambda r: r["commits"][0].__setitem__("review_state", "reviewed"),
        "record claims reviewed",
    )
    expect_error(
        lambda r: r["commits"][0].__setitem__("class", "unknown-class"),
        "unknown class",
    )
    expect_error(
        lambda r: r["commits"][0].__setitem__("paths", []),
        "missing paths",
    )
    expect_error(
        lambda r: r["replay_batches"].append(["x"]),
        "batch covers non replay candidate",
    )
    check.check(module.validate_report(report, None) is True,
                "known-good: generated report validates")


# --- integration: refusals on a temp repo --------------------------------

def make_temp_repo(root):
    git(root, "init", "-q")
    git(root, "config", "user.email", "audit@example.invalid")
    git(root, "config", "user.name", "audit")
    return root


def commit_file(root, name, text, message):
    path = os.path.join(root, name)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)
    git(root, "add", name)
    git(root, "commit", "-q", "-m", message)
    return git(root, "rev-parse", "HEAD").stdout.strip()


def test_refusals(check):
    with tempfile.TemporaryDirectory() as tmp:
        root = make_temp_repo(tmp)
        first = commit_file(root, "a.txt", "one\n", "first")
        # empty commit after a real one
        git(root, "commit", "-q", "--allow-empty", "-m", "empty")
        empty = git(root, "rev-parse", "HEAD").stdout.strip()
        out = os.path.join(tmp, "should-not-exist.json")
        proc = run_cli("--repo", root, "--range", "%s..%s" % (first, empty),
                       "--out", out)
        check.check(proc.returncode == 2 and "no changed paths" in proc.stderr,
                    "empty commit is refused")
        check.check(not os.path.exists(out), "no report written on refusal")

        # merge commit presence is reported, not dropped
        git(root, "checkout", "-q", "-b", "side", "HEAD~1")
        side = commit_file(root, "side.txt", "side\n", "side")
        git(root, "checkout", "-q", "-")
        top = commit_file(root, "top.txt", "top\n", "top")
        git(root, "merge", "-q", "--no-ff", "side", "-m", "merge side")
        merge = git(root, "rev-parse", "HEAD").stdout.strip()
        proc = run_cli("--repo", root, "--range", "%s..%s" % (first, merge),
                       "--out", out)
        check.check(proc.returncode == 2 and "merge" in proc.stderr,
                    "merge commit is refused and reported")

        # non-ancestor range
        proc = run_cli("--repo", root, "--range", "%s..%s" % (merge, first),
                       "--out", out)
        check.check(proc.returncode == 2, "non-ancestor range is refused")

    # invalid revision on the real repo
    bogus = "0" * 40
    proc = run_cli("--range", "%s..%s" % (bogus, TIP), "--out",
                   os.path.join(tempfile.gettempdir(), "nope.json"))
    check.check(proc.returncode == 2, "invalid revision is refused")
    proc = run_cli("--range", "not-a-range", "--out",
                   os.path.join(tempfile.gettempdir(), "nope.json"))
    check.check(proc.returncode == 2, "malformed range is refused")


# --- determinism, CLI check, comparison ----------------------------------

def build_old_fixture(report):
    """Old-style manifest built from the report; re-injects known misjudgments."""

    def item(record, class_name, key):
        entry = {
            "commit": record["commit"],
            "subject": record["subject"],
            "paths": record["path_count"],
            "class": class_name,
        }
        if key == "manual_review":
            entry["asset_paths"] = record["asset_paths"]
        return entry

    old = {
        "base": report["base"],
        "old_tip": report["old_tip"],
        "branch": report["branch"],
        "bootstrap": [report["bootstrap"][0]],
        "counts": {},
        "rules": {},
        "replay_candidates": [],
        "manual_review": [],
        "drop_candidates": [],
    }
    for record in report["commits"]:
        if record["class"] == "replay-candidate":
            old["replay_candidates"].append(
                item(record, "replayable", "replay_candidates")
            )
        elif record["class"] == "manual-review":
            old["manual_review"].append(
                item(record, "mixed-asset-material", "manual_review")
            )
        elif record["class"] == "fold-docs":
            old["drop_candidates"].append(item(record, "docs-only", "drop_candidates"))

    def inject(prefix, class_name, key):
        record = next(
            entry for entry in report["commits"] if entry["commit"].startswith(prefix)
        )
        commit = record["commit"]
        for name in ("replay_candidates", "manual_review", "drop_candidates"):
            old[name] = [entry for entry in old[name] if entry["commit"] != commit]
        old[key].append(item(record, class_name, key))

    inject("97b6d64ec9", "replayable", "replay_candidates")
    inject("99c181462f", "replayable", "replay_candidates")
    inject("62c50cdb87", "docs-only", "drop_candidates")
    return old


def test_cli(module, check):
    tmpdir = tempfile.mkdtemp(prefix="ya-history-replay-")
    first = os.path.join(tmpdir, "report-1.json")
    second = os.path.join(tmpdir, "report-2.json")

    proc = run_cli("--out", first, "--check")
    check.check(proc.returncode == 0, "CLI generation with --check exits 0")
    check.check("range:" in proc.stdout and "commits (non-empty)" in proc.stdout,
                "CLI prints the non-empty range")
    check.check("git commands executed" in proc.stdout,
                "CLI prints the git commands")
    check.check(os.path.exists(first), "CLI writes the report")

    proc = run_cli("--out", second, "--check")
    check.check(proc.returncode == 0, "second CLI run exits 0")
    with open(first, "rb") as handle:
        first_bytes = handle.read()
    with open(second, "rb") as handle:
        second_bytes = handle.read()
    check.check(first_bytes == second_bytes, "report is byte-reproducible")

    proc = run_cli("--check-only", first)
    check.check(proc.returncode == 0 and "check: OK" in proc.stdout,
                "--check-only accepts the generated report")

    with open(first, "r", encoding="utf-8") as handle:
        base_report = json.load(handle)

    # The default report is self-contained: comparison is an explicit input and
    # the selftest must not depend on /tmp or on a history hash that can be GCed.
    check.check(
        "comparison" not in base_report,
        "default report has no external comparison dependency",
    )

    fixture = os.path.join(tmpdir, "old-fixture.json")
    with open(fixture, "w", encoding="utf-8") as handle:
        json.dump(build_old_fixture(base_report), handle)
    compared = os.path.join(tmpdir, "report-compare.json")
    proc = run_cli("--out", compared, "--compare", fixture, "--check")
    check.check(proc.returncode == 0, "fixture comparison run exits 0")
    with open(compared, "r", encoding="utf-8") as handle:
        compared_report = json.load(handle)
    comparison = compared_report["comparison"]
    check.check(comparison["totals_match"] is True,
                "fixture comparison totals match (843)")
    check.check(comparison["old_total_commits"] == 843,
                "fixture old manifest covers 843 commits")
    check.check(bool(comparison["old_manifest_sha256"]),
                "comparison records the input manifest hash")
    changed = {
        item["commit"][:10]: (item["old_class"], item["new_class"])
        for item in comparison["changed"]
    }
    check.check(comparison["changed_count"] == 3,
                "comparison reports exactly the three injected deltas")
    check.check(changed.get("97b6d64ec9") == ("replayable", "manual-review"),
                "fixture: 97b6d64 replayable -> manual-review")
    check.check(changed.get("99c181462f") == ("replayable", "fold-docs"),
                "fixture: 99c18146 replayable -> fold-docs")
    check.check(changed.get("62c50cdb87") == ("docs-only", "replay-candidate"),
                "fixture: 62c50cdb docs-only -> replay-candidate")

    partial = os.path.join(tmpdir, "old-partial.json")
    with open(partial, "w", encoding="utf-8") as handle:
        json.dump(
            {
                "replay_candidates": [
                    {
                        "commit": base_report["replay_candidates"][0]["commit"],
                        "class": "replayable",
                    }
                ]
            },
            handle,
        )
    partial_report = os.path.join(tmpdir, "report-partial.json")
    proc = run_cli("--out", partial_report, "--compare", partial)
    check.check(proc.returncode == 0, "partial fixture comparison runs")
    with open(partial_report, "r", encoding="utf-8") as handle:
        partial_data = json.load(handle)
    check.check(partial_data["comparison"]["totals_match"] is False,
                "partial fixture honestly reports totals mismatch")
    check.check(partial_data["comparison"]["old_total_commits"] == 1,
                "partial fixture old total is one commit")

    proc = run_cli("--out", os.path.join(tmpdir, "nope.json"),
                   "--compare", os.path.join(tmpdir, "missing.json"))
    check.check(proc.returncode == 2, "missing comparison input is refused")


def main():
    module = load_module()
    check = Checker()
    print("repo: %s" % REPO)
    print("module: %s" % MODULE_PATH)
    print("")
    test_known_good(module, check)
    test_known_bad(module, check)
    report = test_real_range(module, check)
    test_report_mutations(module, check, report)
    test_refusals(check)
    test_cli(module, check)
    return check.report()


if __name__ == "__main__":
    sys.exit(main())
