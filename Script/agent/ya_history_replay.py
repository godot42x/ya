#!/usr/bin/env python3
"""Read-only history classifier for the new-main material/asset replay audit.

Purpose
-------
Produce a reproducible classification report for one fixed commit range. This
tool is read-only with respect to git: it only runs rev-parse, rev-list,
diff-tree and log (no fetch, checkout, index, ref or worktree changes) and it
never builds, stubs, commits or rewrites anything. Its single write is the JSON
report path given by --out.

Classification and disposition are separate:

  class        replay-candidate | manual-review | fold-docs | bootstrap-source
  disposition  replay | manual-review | fold | bootstrap-source

No record may claim that a commit has been reviewed, replayed, restored or
approved. The report is explicitly provisional. Batches are suggestions of
history-ordered 8-commit groups, not an execution queue.

Hard failure (exit code 2, nothing written):
  * empty range / unknown revision / base not an ancestor of tip
  * merge commits present (reported, never silently skipped)
  * a commit with no changed paths (unsupported state)
  * unknown diff status code
  * invalid path (absolute, '..' segment, backslash, control character)

Docs-only commits are never dropped: they get the fold-docs class with a
disposition. Design/*.py and other code artifacts are not documentation.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shlex
import sys
from collections import Counter, OrderedDict

SCRIPT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from ya_tools import launch  # noqa: E402  (after sys.path: a script, not a package)

DEFAULT_BASE = "039570590228cb9f3df35fc00e6334e67c5d77e7"
DEFAULT_TIP = "6b1a5d987c3eb321fac75e99aa43c649f194c6ca"
DEFAULT_BRANCH = "new-main"
BOOTSTRAP_COMMIT = "498dbfa392559780df92ff6b83b875e3b8a6f718"

# Lead-reported partial hunk selections. These commits were NOT fully replayed;
# only build/lock/cache hunks were taken into the bootstrap work. Recovery is
# recorded as partial-hunks-selected, never as replayed.
PARTIAL_HUNK_SOURCES = OrderedDict(
    [
        ("35c76e6b39f91b35104b65f3e6bafa541a47acaf",
         "Lead selected build+lock entry-point hunks (Python ya_build/ya_lock)."),
        ("1a63da7f0772358276c3222a09687925c7dd79d5",
         "Lead selected shared-cache / submodule-worktree hunks."),
        ("faed8efb0c111ca16e4185968e63b32877ec7630",
         "Lead selected docs-linter hunks only (routing/index lint guard)."),
    ]
)

SCHEMA = "history-replay-report/1"
DOC_EXTS = {".md", ".txt", ".rst"}
ALLOWED_STATUS = {"A", "M", "D", "T"}  # rename/copy detection is disabled
RENAME_STATUS = {"R", "C"}

# --- path rules -----------------------------------------------------------

INCLUDE_MATERIAL = re.compile(r"(^|/)0_include/(?:[^/]+/)*Material(?:/|$)")
MATERIAL_DIR = re.compile(r"(^|/)Material/")
MATERIAL_BASENAME = re.compile(r"(?:^|/)[^/]*Material[^/]*$")
RESOURCE_ROOT = re.compile(r"^Engine/Source/Framework/Resource(?:/|$)")
CONTENT_ROOT = re.compile(r"^Engine/Content(?:/|$)")
ASSET_IDENTIFIER = re.compile(
    r"(?:^|/)[^/]*(?:AssetRef|AssetIndex|AssetDependenc|AssetMeta|AssetManager|"
    r"AssetDatabase|AssetDocument|AssetSlot|AssetBundle|AssetInspection|"
    r"AssetTexture|AssetRuntime|AssetHandle|AssetFile|AssetSource|AssetCook|"
    r"AssetDefinition|AssetImport)[^/]*$"
)
ASSET_DIR = re.compile(r"(^|/)Assets?/")
# Resource tests are the Resource-module suites, not every test whose name
# contains "Resource" (FrameResourceSet/SceneFamilyResources are renderer
# internals and stay replay-candidate).
TEST_RESOURCE_DIR = re.compile(
    r"^(?:Engine/Test|test)/(?:Source/)?(?:Resource|ResourceImport|ResourceRuntime)/"
)
TEST_MATERIAL_OR_ASSET_NAME = re.compile(
    r"^(?:Engine/Test|test)/.*(?:Material|Asset)[^/]*$"
)
MATERIAL_SHADERS = {"PBRForward.slang", "GBufferPass_PBR.slang", "LightPass.slang"}
MATERIAL_SHADER_DIR = re.compile(r"^Engine/Shader/.*Material[^/]*\.slang$")

SUBJECT_MANUAL = re.compile(r"(?:\[(?:material|assets?|resource)\b)|材质", re.IGNORECASE)
SUBJECT_ASSET_DOC = re.compile(r"\[(?:asset|material|resource)", re.IGNORECASE)


class ReplayError(Exception):
    """Unsupported state or invalid input; the classifier refuses to guess."""


_GIT_COMMANDS = []


def _git(repo, argv):
    cmd = ["git", *argv]
    # Evidence is the real argv, never a placeholder template.
    _GIT_COMMANDS.append(shlex.join(cmd))
    try:
        proc = launch.probe(cmd, cwd=repo)
    except OSError as exc:  # pragma: no cover - git missing
        raise ReplayError("cannot execute git: %s" % exc)
    if proc.returncode != 0:
        raise ReplayError(
            "git command failed (%d): git %s\n%s"
            % (proc.returncode, " ".join(argv), proc.stderr.strip())
        )
    return proc.stdout


def resolve_commit(repo, rev):
    if not rev or any(ch.isspace() for ch in rev):
        raise ReplayError("invalid revision %r" % rev)
    out = _git(repo, ["rev-parse", "--verify", rev + "^{commit}"])
    return out.strip()


def require_non_empty_range(repo, base, tip):
    base_sha = resolve_commit(repo, base)
    tip_sha = resolve_commit(repo, tip)
    anc = launch.probe(
        ["git", "merge-base", "--is-ancestor", base_sha, tip_sha], cwd=repo
    )
    _GIT_COMMANDS.append(
        shlex.join(["git", "merge-base", "--is-ancestor", base_sha, tip_sha])
    )
    if anc.returncode != 0:
        raise ReplayError(
            "base %s is not an ancestor of tip %s; refusing to classify a "
            "range with unknown history" % (base_sha, tip_sha)
        )
    commits = _git(
        repo, ["rev-list", "--reverse", "%s..%s" % (base_sha, tip_sha)]
    ).split()
    if not commits:
        raise ReplayError("empty range %s..%s" % (base_sha, tip_sha))
    merges = _git(
        repo, ["rev-list", "--merges", "%s..%s" % (base_sha, tip_sha)]
    ).split()
    if merges:
        raise ReplayError(
            "unsupported: %d merge commit(s) in range; report them instead of "
            "dropping/linearising: %s" % (len(merges), ", ".join(merges))
        )
    return base_sha, tip_sha, commits


def load_subjects(repo, base_sha, tip_sha):
    out = _git(
        repo,
        ["log", "--reverse", "--no-decorate", "--format=%H%x1f%s",
         "%s..%s" % (base_sha, tip_sha)],
    )
    subjects = {}
    for line in out.splitlines():
        if not line:
            continue
        commit, _, subject = line.partition("\x1f")
        subjects[commit] = subject
    return subjects


_ZERO = "\0"


def parse_name_status_z(out, commit):
    tokens = out.split(_ZERO)
    i = 0
    entries = []
    while i < len(tokens):
        token = tokens[i]
        if token == "":
            i += 1
            continue
        letter = token[0]
        if letter in RENAME_STATUS:
            raise ReplayError(
                "unsupported rename/copy diff status %r in commit %s; the loader "
                "runs diff-tree without rename detection, so a rename must appear "
                "as a delete+add pair" % (token, commit)
            )
        if letter not in ALLOWED_STATUS:
            raise ReplayError(
                "unknown diff status %r in commit %s; refusing to guess"
                % (token, commit)
            )
        if i + 1 >= len(tokens):
            raise ReplayError("malformed diff entry in commit %s" % commit)
        entries.append((token, tokens[i + 1]))
        i += 2
    return entries


def validate_path(path, commit="<synthetic>"):
    if not isinstance(path, str) or not path:
        raise ReplayError("invalid empty path in commit %s" % commit)
    if path.startswith("/"):
        raise ReplayError("invalid absolute path %r in commit %s" % (path, commit))
    if "\\" in path:
        raise ReplayError("invalid backslash path %r in commit %s" % (path, commit))
    if any(ord(ch) < 32 for ch in path):
        raise ReplayError("invalid control character in path %r" % path)
    parts = path.split("/")
    if any(part in ("", ".", "..") for part in parts):
        raise ReplayError(
            "invalid path %r in commit %s (empty/./.. segment)" % (path, commit)
        )
    return path


def load_paths(repo, commit):
    out = _git(
        repo,
        ["diff-tree", "--no-commit-id", "--name-status", "-r", "-z", commit],
    )
    entries = parse_name_status_z(out, commit)
    paths = [validate_path(path, commit) for _status, path in entries]
    if not paths:
        raise ReplayError(
            "unsupported commit %s has no changed paths (empty commit)" % commit
        )
    return paths


# --- classification -------------------------------------------------------

def is_doc_path(path):
    ext = os.path.splitext(path)[1].lower()
    if ext in DOC_EXTS:
        return True
    if path.startswith(".agents/plan/") and ext == ".json":
        return True
    return False


def match_manual_path(path):
    """Return (rule, detail) when the path belongs to the asset/material domain."""
    if INCLUDE_MATERIAL.search(path):
        return ("include-material", path)
    if MATERIAL_DIR.search(path):
        return ("material-directory", path)
    if MATERIAL_BASENAME.search(path):
        return ("material-identifier", path)
    if RESOURCE_ROOT.search(path):
        return ("resource-module", path)
    if CONTENT_ROOT.search(path):
        return ("engine-content-asset", path)
    if path.startswith("Example/HelloMaterial/Content/Scenes/"):
        return ("material-example-authoring", path)
    if ASSET_IDENTIFIER.search(path):
        return ("asset-identifier", path)
    if ASSET_DIR.search(path):
        return ("asset-directory", path)
    if TEST_RESOURCE_DIR.search(path) or TEST_MATERIAL_OR_ASSET_NAME.search(path):
        return ("resource-material-test", path)
    if path.startswith("Engine/Shader/"):
        basename = path.rsplit("/", 1)[-1]
        if basename in MATERIAL_SHADERS or MATERIAL_SHADER_DIR.match(path) \
                or "Material" in basename:
            return ("material-shader-boundary", path)
    return None


def doc_fold_hint(paths):
    for path in paths:
        if path.startswith(".agents/skills/"):
            return "skills"
        if path.startswith(".agents/memories/"):
            return "memories"
        if path.startswith(".agents/proposal/"):
            return "proposal"
        if path.startswith(".agents/plan/asset-pipeline/"):
            return "asset-pipeline-contract"
    for path in paths:
        if path.startswith(".agents/plan/"):
            return "plan-archive"
    return "documentation"


FOLD_REVIEW_HINTS = {"skills", "memories", "proposal", "asset-pipeline-contract"}


def classify(paths, subject, commit="<synthetic>"):
    for path in paths:
        validate_path(path, commit)
    reasons = []
    doc_flags = [is_doc_path(path) for path in paths]
    all_docs = bool(paths) and all(doc_flags)

    if all_docs:
        fold_hint = doc_fold_hint(paths)
        review_required = fold_hint in FOLD_REVIEW_HINTS or bool(
            SUBJECT_ASSET_DOC.search(subject)
        )
        reasons.append(
            {
                "rule": "docs-only",
                "detail": "all %d path(s) are documentation or plan data" % len(paths),
            }
        )
        reasons.append(
            {
                "rule": "fold-hint:%s" % fold_hint,
                "detail": "fold into the matching checkpoint; never auto-drop",
            }
        )
        if review_required:
            reasons.append(
                {
                    "rule": "review-required",
                    "detail": "project contract/knowledge (skills, memories, proposal "
                              "or asset-pipeline plan) must be folded or reviewed",
                }
            )
        return {
            "class": "fold-docs",
            "disposition": "fold",
            "review_required": review_required,
            "fold_hint": fold_hint,
            "reasons": reasons,
        }

    manual = []
    for path in paths:
        hit = match_manual_path(path)
        if hit:
            manual.append((hit[0], hit[1]))
    if manual:
        rule, detail = manual[0]
        reasons.append({"rule": rule, "detail": detail})
        for extra_rule, extra_path in manual[1:]:
            reasons.append({"rule": extra_rule, "detail": extra_path})
        reasons.append(
            {
                "rule": "manual-rebuild-policy",
                "detail": "asset/material capability is rebuilt in place, never replayed",
            }
        )
        return {
            "class": "manual-review",
            "disposition": "manual-review",
            "review_required": True,
            "fold_hint": None,
            "reasons": reasons,
        }

    subject_hit = SUBJECT_MANUAL.search(subject)
    if subject_hit:
        reasons.append(
            {
                "rule": "subject-asset-material",
                "detail": "subject identifies the asset/material domain: %r" % subject,
            }
        )
        reasons.append(
            {
                "rule": "manual-rebuild-policy",
                "detail": "asset/material capability is rebuilt in place, never replayed",
            }
        )
        return {
            "class": "manual-review",
            "disposition": "manual-review",
            "review_required": True,
            "fold_hint": None,
            "reasons": reasons,
        }

    if any(doc_flags):
        reasons.append(
            {
                "rule": "mixed-plan-docs",
                "detail": "%d documentation/plan path(s) must fold into this "
                          "checkpoint rather than be dropped"
                          % sum(1 for flag in doc_flags if flag),
            }
        )
    reasons.append(
        {
            "rule": "non-asset-material-code",
            "detail": "no asset/material path or subject signal",
        }
    )
    return {
        "class": "replay-candidate",
        "disposition": "replay",
        "review_required": False,
        "fold_hint": None,
        "reasons": reasons,
    }


def classify_commit(commit, subject, paths):
    result = classify(paths, subject, commit)
    recovery = "none"
    recovery_note = ""
    if commit == BOOTSTRAP_COMMIT:
        result = {
            "class": "bootstrap-source",
            "disposition": "bootstrap-source",
            "review_required": True,
            "fold_hint": None,
            "reasons": [
                {
                    "rule": "bootstrap-source",
                    "detail": "Lead-designated entry-point source commit; new-main "
                              "recreated the entry points, so this is a source "
                              "reference, not a replay of the source content",
                }
            ],
        }
        recovery = "bootstrap-source"
        recovery_note = (
            "Recorded as bootstrap source only; its content was re-created in "
            "new-main and is not claimed as replayed."
        )
    elif commit in PARTIAL_HUNK_SOURCES:
        recovery = "partial-hunks-selected"
        recovery_note = PARTIAL_HUNK_SOURCES[commit] + " Not fully replayed."
        result["reasons"].append(
            {
                "rule": "partial-hunks-selected",
                "detail": recovery_note,
            }
        )

    asset_paths = []
    if result["class"] == "manual-review":
        manual_rules = {
            "include-material",
            "material-directory",
            "material-identifier",
            "resource-module",
            "engine-content-asset",
            "asset-identifier",
            "asset-directory",
            "resource-material-test",
            "material-shader-boundary",
        }
        seen = set()
        for reason in result["reasons"]:
            if reason["rule"] in manual_rules and reason["detail"] not in seen:
                seen.add(reason["detail"])
                asset_paths.append(reason["detail"])

    return {
        "commit": commit,
        "subject": subject,
        "paths": paths,
        "path_count": len(paths),
        "asset_paths": asset_paths,
        "class": result["class"],
        "disposition": result["disposition"],
        "review_required": result["review_required"],
        "fold_hint": result["fold_hint"],
        "review_state": "unreviewed",
        "recovery": recovery,
        "recovery_note": recovery_note,
        "reasons": result["reasons"],
    }


# --- report ---------------------------------------------------------------

_HEX40 = re.compile(r"\b[0-9a-f]{40}\b")


def summarize_git_commands(commands):
    summary = Counter(_HEX40.sub("<rev>", command) for command in commands)
    return [
        OrderedDict([("template", template), ("count", count)])
        for template, count in sorted(summary.items())
    ]


def build_report(repo, base, tip, branch, old_manifest=None):
    _GIT_COMMANDS.clear()
    base_sha, tip_sha, commits = require_non_empty_range(repo, base, tip)
    subjects = load_subjects(repo, base_sha, tip_sha)
    missing = [commit for commit in commits if commit not in subjects]
    if missing:
        raise ReplayError("no subject for commit(s): %s" % ", ".join(missing))
    records = []
    for commit in commits:
        paths = load_paths(repo, commit)
        records.append(classify_commit(commit, subjects[commit], paths))

    by_class = OrderedDict()
    for name in ("replay-candidate", "manual-review", "fold-docs", "bootstrap-source"):
        by_class[name] = [record for record in records if record["class"] == name]
    counts = OrderedDict(
        [("total", len(records))]
        + [(name, len(by_class[name])) for name in by_class]
        + [("drop", 0)]
    )
    disposition_counts = Counter(record["disposition"] for record in records)
    recovery_counts = Counter(record["recovery"] for record in records)

    replay = by_class["replay-candidate"]
    batches = [
        [record["commit"] for record in replay[i:i + 8]]
        for i in range(0, len(replay), 8)
    ]

    report = OrderedDict(
        [
            ("schema_version", SCHEMA),
            ("provisional", True),
            (
                "provisional_note",
                "Classification report only. No commit has been reviewed, "
                "replayed, restored, approved or dropped. replay_batches are "
                "history-ordered 8-commit suggestions, not an execution queue; "
                "dependency review is required before any cherry-pick.",
            ),
            ("base", base_sha),
            ("old_tip", tip_sha),
            ("branch", branch),
            ("range", "%s..%s" % (base_sha, tip_sha)),
            (
                "classifier",
                OrderedDict(
                    [
                        ("script", "Script/agent/ya_history_replay.py"),
                        ("schema", SCHEMA),
                        ("python", "%d.%d.%d" % sys.version_info[:3]),
                        ("read_only", True),
                    ]
                ),
            ),
            ("bootstrap", [BOOTSTRAP_COMMIT]),
            (
                "bootstrap_source",
                [
                    OrderedDict(
                        [
                            ("commit", BOOTSTRAP_COMMIT),
                            ("recovery", "bootstrap-source"),
                            (
                                "note",
                                "Source commit for the new-main entry points; "
                                "content was re-created, not replayed.",
                            ),
                        ]
                    )
                ],
            ),
            ("counts", counts),
            (
                "counts_legacy",
                OrderedDict(
                    [
                        (
                            "replayable",
                            counts["replay-candidate"] + counts["bootstrap-source"],
                        ),
                        ("docs-only", counts["fold-docs"]),
                        ("mixed-asset-material", counts["manual-review"]),
                        ("asset-material-only", 0),
                        (
                            "note",
                            "Best-effort old-vocabulary mapping for readers of the "
                            "initial manifest. mixed-asset-material and "
                            "asset-material-only are collapsed into manual-review; "
                            "docs-only is fold-docs (never dropped). Do not treat "
                            "this mapping as a 1:1 comparison.",
                        ),
                    ]
                ),
            ),
            ("disposition_counts", OrderedDict(sorted(disposition_counts.items()))),
            ("recovery_counts", OrderedDict(sorted(recovery_counts.items()))),
            (
                "review_state",
                OrderedDict(
                    [
                        ("reviewed_commits", 0),
                        ("replayed_commits", 0),
                        ("restored_commits", 0),
                        ("note", "Every record is provisional-unreviewed."),
                    ]
                ),
            ),
            (
                "rules",
                OrderedDict(
                    [
                        ("classification", "replay-candidate / manual-review / "
                                           "fold-docs / bootstrap-source"),
                        ("disposition", "replay / manual-review / fold / "
                                        "bootstrap-source"),
                        (
                            "manual_review",
                            "any Resource or Material/Asset path or identifier, "
                            "0_include/**/Material, Engine/Content, material shader "
                            "boundary (PBRForward, GBufferPass_PBR, LightPass, "
                            "*Material*.slang), asset/material subject signal",
                        ),
                        (
                            "fold_docs",
                            "pure documentation/plan-data only; never dropped; "
                            "skills/memories/proposal/asset-pipeline contracts "
                            "require fold or review",
                        ),
                        (
                            "not_docs",
                            "Design/*.py and other code/config/asset artifacts are "
                            "not documentation",
                        ),
                        (
                            "merge_policy",
                            "merge commits are unsupported and reported, never "
                            "silently dropped",
                        ),
                        (
                            "renames",
                            "unsupported: diff-tree runs without rename detection, "
                            "so a rename appears as a delete+add pair and both paths "
                            "are classified; R/C statuses are rejected",
                        ),
                        ("batch_size", 8),
                    ]
                ),
            ),
            ("git_commands", list(_GIT_COMMANDS)),
            ("git_commands_summary", summarize_git_commands(_GIT_COMMANDS)),
            ("commits", records),
            ("replay_candidates", by_class["replay-candidate"]),
            ("manual_review", by_class["manual-review"]),
            ("fold_docs", by_class["fold-docs"]),
            (
                "drop_candidates",
                [],
            ),
            (
                "drop_policy",
                "No commit is auto-dropped. fold-docs carries a fold disposition; "
                "anything that cannot be folded must be reviewed.",
            ),
            (
                "replay_batches",
                batches,
            ),
            (
                "replay_batches_meta",
                OrderedDict(
                    [
                        ("provisional", True),
                        ("execution_queue", False),
                        ("batch_size", 8),
                        ("batch_count", len(batches)),
                        (
                            "note",
                            "History-ordered suggestions only; a batch may contain "
                            "commits whose dependencies were classified manual-review "
                            "or fold-docs, so review the dependency edges before "
                            "cherry-picking.",
                        ),
                    ]
                ),
            ),
        ]
    )
    if old_manifest:
        report["comparison"] = compare_with_old(old_manifest, records, counts)
    validate_report(report, [record["commit"] for record in records])
    return report


OLD_CLASS_CANON = {
    "replayable": "replay",
    "mixed-asset-material": "manual",
    "asset-material-only": "manual",
    "docs-only": "docs",
}
NEW_CLASS_CANON = {
    "replay-candidate": "replay",
    "bootstrap-source": "replay",
    "manual-review": "manual",
    "fold-docs": "docs",
}


def compare_with_old(path, records, counts):
    try:
        with open(path, "r", encoding="utf-8") as handle:
            raw = handle.read()
        old = json.loads(raw)
    except (OSError, ValueError) as exc:
        raise ReplayError(
            "cannot read comparison manifest %s: %s" % (path, exc)
        )
    old_class = {}
    for key, default in (
        ("replay_candidates", "replayable"),
        ("manual_review", "mixed-asset-material"),
        ("drop_candidates", "docs-only"),
    ):
        for entry in old.get(key, []):
            if isinstance(entry, dict):
                old_class[entry.get("commit")] = entry.get("class", default)
    for entry in old.get("bootstrap", []):
        commit = entry if isinstance(entry, str) else entry.get("commit")
        if commit:
            old_class.setdefault(commit, "replayable")

    transitions = Counter()
    changed = []
    new_class = {}
    for record in records:
        commit = record["commit"]
        new_class[commit] = record["class"]
        old_name = old_class.get(commit)
        if old_name is None:
            continue
        old_canon = OLD_CLASS_CANON.get(old_name, "unknown")
        new_canon = NEW_CLASS_CANON[record["class"]]
        transitions[(old_name, record["class"])] += 1
        if old_canon != new_canon:
            changed.append(
                OrderedDict(
                    [
                        ("commit", commit),
                        ("subject", record["subject"]),
                        ("old_class", old_name),
                        ("new_class", record["class"]),
                    ]
                )
            )

    old_total = sum(
        len(old.get(key, []))
        for key in ("replay_candidates", "manual_review", "drop_candidates")
    ) + len(old.get("bootstrap", []))
    return OrderedDict(
        [
            ("old_manifest", os.path.abspath(path)),
            ("old_manifest_sha256", hashlib.sha256(raw.encode("utf-8")).hexdigest()),
            ("old_total_commits", old_total),
            ("new_total_commits", len(records)),
            (
                "totals_match",
                old_total == len(records),
            ),
            (
                "transitions",
                [
                    OrderedDict(
                        [
                            ("old_class", old_name),
                            ("new_class", new_class_name),
                            ("count", count),
                        ]
                    )
                    for (old_name, new_class_name), count in sorted(transitions.items())
                ],
            ),
            ("changed_count", len(changed)),
            ("changed", changed),
            (
                "policy_change",
                OrderedDict(
                    [
                        (
                            "old_docs_policy",
                            old.get("rules", {}).get("docs_only_policy", "drop-or-fold"),
                        ),
                        (
                            "new_docs_policy",
                            "fold-docs: never auto-dropped; skills/memories/"
                            "proposal/asset-pipeline contracts are fold-or-review",
                        ),
                    ]
                ),
            ),
        ]
    )


def validate_report(report, commits_from_git):
    commits = [record["commit"] for record in report["commits"]]
    if len(commits) != len(set(commits)):
        raise ReplayError("report has duplicate commits")
    if commits_from_git and commits != commits_from_git:
        raise ReplayError("report commit order/contents differ from git rev-list")
    if not report["commits"]:
        raise ReplayError("report has no commits")
    forbidden = {"reviewed", "replayed", "restored", "approved"}
    for record in report["commits"]:
        if record["review_state"] in forbidden:
            raise ReplayError("record claims a completed state: %s" % record["commit"])
        if record["recovery"] not in ("none", "bootstrap-source", "partial-hunks-selected"):
            raise ReplayError("unknown recovery state %r" % record["recovery"])
        if record["class"] not in NEW_CLASS_CANON:
            raise ReplayError("unknown class %r" % record["class"])
        if record["disposition"] not in ("replay", "manual-review", "fold", "bootstrap-source"):
            raise ReplayError("unknown disposition %r" % record["disposition"])
        if not record["paths"] or record["path_count"] != len(record["paths"]):
            raise ReplayError("bad path list for %s" % record["commit"])
        if not record["reasons"]:
            raise ReplayError("no reason for %s" % record["commit"])
        if record["class"] == "fold-docs" and record["disposition"] != "fold":
            raise ReplayError("fold-docs must carry fold disposition")
        if record["class"] == "replay-candidate" and record["disposition"] != "replay":
            raise ReplayError("replay-candidate must carry replay disposition")
    for name in ("replay-candidate", "manual-review", "fold-docs", "bootstrap-source"):
        count = report["counts"][name]
        if count != len([r for r in report["commits"] if r["class"] == name]):
            raise ReplayError("count mismatch for %s" % name)
    if report["counts"]["total"] != len(report["commits"]):
        raise ReplayError("total count mismatch")
    if report["drop_candidates"]:
        raise ReplayError("docs-only commits must not be dropped")
    replay = [r["commit"] for r in report["commits"] if r["class"] == "replay-candidate"]
    flat = [commit for batch in report["replay_batches"] for commit in batch]
    if flat != replay:
        raise ReplayError("replay_batches must list replay candidates in history order")
    if any(len(batch) == 0 or len(batch) > 8 for batch in report["replay_batches"]):
        raise ReplayError("batch size out of range")
    return True


# --- CLI ------------------------------------------------------------------

def build_parser():
    parser = argparse.ArgumentParser(
        description="Read-only history classifier for the new-main replay audit."
    )
    parser.add_argument("--repo", default=None, help="repository root")
    parser.add_argument("--range", default="%s..%s" % (DEFAULT_BASE, DEFAULT_TIP),
                        help="BASE..TIP (default: fixed new-main audit range)")
    parser.add_argument("--branch", default=DEFAULT_BRANCH)
    parser.add_argument("--out", default=None,
                        help="report path (default: .agents/plan/material-framework/"
                             "history-replay-manifest.json)")
    parser.add_argument("--compare", default=None,
                        help="previous manifest to quantify classification deltas")
    parser.add_argument("--check", action="store_true",
                        help="validate the report; exit 2 on any inconsistency")
    parser.add_argument("--check-only", default=None,
                        help="validate an existing report without regenerating")
    parser.add_argument("--no-write", action="store_true",
                        help="classify and validate, write nothing")
    parser.add_argument("--verbose", action="store_true",
                        help="print every git command as it runs")
    return parser


def split_range(value):
    if ".." not in value:
        raise ReplayError("range must be BASE..TIP, got %r" % value)
    base, tip = value.split("..", 1)
    if not base or not tip:
        raise ReplayError("range must be BASE..TIP, got %r" % value)
    return base, tip


def main(argv=None):
    args = build_parser().parse_args(argv)
    repo = args.repo or os.path.dirname(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    )
    try:
        if args.check_only:
            with open(args.check_only, "r", encoding="utf-8") as handle:
                report = json.load(handle)
            validate_report(report, None)
            print("check: OK (%d commits, %s)" % (
                report["counts"]["total"], report["range"]))
            return 0
        base, tip = split_range(args.range)
        print("repo: %s" % repo)
        print("range: %s..%s (requested)" % (base, tip))
        report = build_report(repo, base, tip, args.branch, args.compare)
        if args.verbose:
            for command in report["git_commands"]:
                print("git: %s" % command)
        print("range: %s -> %d commits (non-empty)" % (report["range"],
                                                       report["counts"]["total"]))
        print("git commands executed: %d" % len(report["git_commands"]))
        for row in report["git_commands_summary"]:
            print("  %5d  %s" % (row["count"], row["template"]))
        print("counts: %s" % json.dumps(report["counts"], ensure_ascii=False))
        if "comparison" in report:
            comparison = report["comparison"]
            print("comparison: old=%d new=%d changed=%d" % (
                comparison["old_total_commits"],
                comparison["new_total_commits"],
                comparison["changed_count"],
            ))
        if args.check:
            validate_report(report, None)
            print("check: OK")
        out = args.out
        if out is None:
            out = os.path.join(
                repo, ".agents", "plan", "material-framework",
                "history-replay-manifest.json",
            )
        if args.no_write:
            print("write: skipped (--no-write)")
        else:
            with open(out, "w", encoding="utf-8") as handle:
                json.dump(report, handle, ensure_ascii=False, indent=2)
                handle.write("\n")
            print("wrote: %s" % out)
        return 0
    except ReplayError as exc:
        sys.stderr.write("ERROR: %s\n" % exc)
        sys.stderr.write("classification refused; no report written.\n")
        return 2


if __name__ == "__main__":
    sys.exit(main())
