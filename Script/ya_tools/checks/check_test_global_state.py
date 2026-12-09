#!/usr/bin/env python3
"""A test that changes process-wide state restores it, or the next suite inherits the change.

`selectRenderTier` is process-wide. `RenderProfileTest` ended with the selection left on
`compatible`, and the cases after it in gtest order -- `AppLifecycleTest`,
`AppScreenshotCaptureTest`, `RenderRuntimeSnapshotTest` -- then ran on an index encoding nobody
asked for (c9746819f). Nothing failed: the case that leaked passed, and the damage surfaced in a
different suite, where it reads as a rendering defect rather than as leaked state.

The shape is mechanical, so it is judged mechanically. A test translation unit that names one of
PROCESS_GLOBAL_SELECTORS must

  * put every case in a fixture -- `TEST_F`, never a bare `TEST`, and
  * have that fixture override both `SetUp()` and `TearDown()`, the pair that saves and restores.

What this cannot judge is whether `TearDown` restores the value `SetUp` saved; that stays a rule
and a review question. What it does judge is the shape that shipped broken: a case with no way
back to the state it found.

PROCESS_GLOBAL_SELECTORS defines the scope of this rule: adding a process-global selector to the
engine means listing it here, and a name that is not listed is not judged. A file that must
depart from the shape carries `ya-lint: allow-test-global-state <reason>` with a non-empty reason.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_test_global_state [--self-test]
"""

from __future__ import annotations

import argparse
import re
import sys

from ya_tools.paths import REPO_ROOT

TEST_ROOT = REPO_ROOT / "Engine" / "Test"
SUFFIXES = (".cpp",)
WAIVER = "ya-lint: allow-test-global-state"
BLOCK_COMMENT = re.compile(r"/\*.*?\*/", re.S)
BARE_CASE = re.compile(r"\bTEST\s*\(")
SET_UP = re.compile(r"\bvoid\s+SetUp\s*\(\s*\)\s*override")
TEAR_DOWN = re.compile(r"\bvoid\s+TearDown\s*\(\s*\)\s*override")

#: The process-wide selectors a test may touch. A selector that is not listed is not judged.
PROCESS_GLOBAL_SELECTORS = ("selectRenderTier",)


def strip_comments(text: str) -> str:
    """Code only: a selector named in a comment is prose about the state, not a change to it."""
    without_block = BLOCK_COMMENT.sub(lambda match: "\n" * match.group(0).count("\n"), text)
    return "\n".join(line.split("//", 1)[0] for line in without_block.splitlines())


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def waived(text: str) -> bool:
    """A waiver is a line carrying the marker and a reason; an empty reason is not a waiver."""
    for line in text.splitlines():
        found = line.find(WAIVER)
        if found >= 0 and line[found + len(WAIVER):].strip(" \t:;|*) "):
            return True
    return False


def scan_text(text: str, label: str = "<text>") -> list[str]:
    code = strip_comments(text)
    used = [name for name in PROCESS_GLOBAL_SELECTORS
            if re.search(r"\b" + re.escape(name) + r"\s*\(", code)]
    if not used or waived(text):
        return []
    problems: list[str] = []
    bare = BARE_CASE.search(code)
    if bare is not None:
        problems.append(
            label + ":" + str(line_of(code, bare.start())) + ": " + used[0]
            + " changes process-wide state, so every case in this file must be a TEST_F; a bare"
            " TEST has no TearDown to restore with")
    for pattern, what in ((SET_UP, "SetUp"), (TEAR_DOWN, "TearDown")):
        if pattern.search(code) is None:
            problems.append(
                label + ": " + used[0] + " changes process-wide state but no fixture overrides "
                + what + "(); save in SetUp and restore in TearDown, or add a"
                " '// " + WAIVER + " <reason>' line to this file")
    return problems


def scan_corpus(files: dict[str, str]) -> list[str]:
    problems: list[str] = []
    for label, text in files.items():
        problems += scan_text(text, label)
    return problems


def sources() -> dict[str, str]:
    files: dict[str, str] = {}
    for path in sorted(TEST_ROOT.rglob("*")):
        if path.suffix in SUFFIXES and path.is_file():
            key = str(path.relative_to(REPO_ROOT))
            files[key] = path.read_text(encoding="utf-8", errors="replace")
    return files


RESTORING = """
#include "Render3D/Profile/RenderProfile.h"
#include <gtest/gtest.h>
namespace ya { namespace {
class RenderProfileTest : public ::testing::Test
{
  protected:
    void SetUp() override { _previous = currentRenderTierName(); }
    void TearDown() override { selectRenderTier(_previous); }
  private:
    std::string _previous;
};
} }
TEST_F(RenderProfileTest, A) { ASSERT_TRUE(selectRenderTier("compatible")); }
"""

BARE = RESTORING.replace("TEST_F(RenderProfileTest, A)", "TEST(T, A)")
NO_TEARDOWN = RESTORING.replace("void TearDown() override { selectRenderTier(_previous); }", "")
NO_SETUP = RESTORING.replace("void SetUp() override { _previous = currentRenderTierName(); }", "")
COMMENT_ONLY = """
#include <gtest/gtest.h>
// selectRenderTier is process-wide, see check_test_global_state.py
TEST(Unrelated, A) { EXPECT_TRUE(true); }
"""
UNRELATED = """
#include <gtest/gtest.h>
TEST(Unrelated, A) { EXPECT_TRUE(true); }
"""
WAIVED = BARE.replace("TEST(T, A)", "// ya-lint: allow-test-global-state restored by the harness\nTEST(T, A)")
EMPTY_WAIVER = BARE.replace("TEST(T, A)", "// ya-lint: allow-test-global-state\nTEST(T, A)")

CASES: tuple[tuple[str, str, bool], ...] = (
    ("a fixture with SetUp+TearDown passes", RESTORING, True),
    ("a bare TEST that changes the selection fails", BARE, False),
    ("a fixture with no TearDown fails", NO_TEARDOWN, False),
    ("a fixture with no SetUp fails", NO_SETUP, False),
    ("a selector named only in a comment passes", COMMENT_ONLY, True),
    ("a bare TEST that touches no selector passes", UNRELATED, True),
    ("a waiver with a reason passes", WAIVED, True),
    ("a waiver without a reason fails", EMPTY_WAIVER, False),
)


def run_self_test() -> int:
    failures = 0
    for name, text, should_pass in CASES:
        problems = scan_text(text, "<case>")
        ok = (not problems) == should_pass
        print("self-test " + ("PASS" if ok else "FAIL") + ": " + name)
        if not ok:
            failures += 1
            for problem in problems:
                print("    " + problem)
    total = len(CASES)
    print("self-test: " + str(total - failures) + "/" + str(total) + " as expected")
    return 1 if failures else 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Process-wide test state (see the module docstring).")
    parser.add_argument("--self-test", action="store_true",
                        help="mutation cases: each must turn this gate red or green")
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    problems = scan_corpus(sources())
    for problem in problems:
        print("TEST GLOBAL STATE " + problem)
    if problems:
        print("")
        print(str(len(problems)) + " problem(s): a test that changes process-wide state must put"
              " every case in a fixture and restore the state in TearDown")
        return 1
    print("test global state: ok (" + str(len(PROCESS_GLOBAL_SELECTORS)) + " selector(s) judged)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))