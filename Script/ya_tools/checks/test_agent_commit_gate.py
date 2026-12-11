"""Commit-message and index/range regressions against disposable repositories."""
from __future__ import annotations

import contextlib
import dataclasses
import io
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from ya_tools import launch
from ya_tools.checks import ya_agent_commit_gate as gate


class CommitGateTest(unittest.TestCase):
    def setUp(self):
        self.stdout = self.enterContext(contextlib.redirect_stdout(io.StringIO()))
        self.stderr = self.enterContext(contextlib.redirect_stderr(io.StringIO()))
        temporary = tempfile.TemporaryDirectory(prefix="ya-commit-gate-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.enterContext(mock.patch.object(gate, "ROOT", self.root))
        self.enterContext(mock.patch.object(gate, "MESSAGE_OVERRIDE", []))
        self.git("init", "-q")
        self.git("config", "commit.gpgsign", "false")
        self.git("config", "user.name", "Gate Test")
        self.git("config", "user.email", "gate@example.invalid")
        self.git("config", "core.hooksPath", str(self.root / "no-hooks"))
        # A machine-wide core.fsmonitor=true makes a throwaway repo wait on a daemon that has
        # nothing to watch; the fixture owns its git config and must not inherit that hang.
        self.git("config", "core.fsmonitor", "false")
        self.git("commit", "-q", "--allow-empty", "-m", "[test] base")
        self.base = self.git("rev-parse", "HEAD").strip()


    def git(self, *args):
        out = launch.probe(["git", *args], cwd=self.root, capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        return out.stdout

    def stage(self, path, text="change\n"):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")
        self.git("add", "--", path)

    def test_independent_docs_pass_in_staged_and_range_modes(self):
        self.stage("README.md")
        self.assertEqual(gate.main(["--staged", "--message", "[docs] explain setup"]), 0)
        self.git("commit", "-q", "-m", "[docs] explain setup")
        self.assertEqual(gate.run_range(f"{self.base}..HEAD"), 0)

    def test_agent_docs_pass_without_override_and_still_get_linted(self):
        self.stage(".agents/skills/example/SKILL.md")
        with mock.patch.object(gate, "lint_docs", return_value=[]) as lint:
            self.assertEqual(gate.main(["--staged", "--message", "[docs] clarify ownership"]), 0)
        lint.assert_called_once_with([".agents/skills/example/SKILL.md"])

    def test_subject_boundary_and_literal_newlines(self):
        prefix = "[agent] "
        self.assertEqual(gate.check_message(prefix + "x" * (72 - len(prefix))), [])
        self.assertTrue(gate.check_message(prefix + "x" * (73 - len(prefix))))
        self.assertTrue(gate.check_message("[agent] title\\n\\nbody"))
        self.assertTrue(gate.check_message("missing module"))

    def test_vulkan_only_attestation_passes(self):
        paths = ["Engine/Source/Framework/RHI/Core/Upload.cpp"]
        message = "[rhi] retain uploads\n\nVerified: vulkan=./ya run HelloMaterial exit=0\n"
        self.assertEqual(gate.check_capability_verification(paths, message), [])
        self.assertEqual(gate.check_capability_verification(
            paths, "Verified: vulkan=legacy-vk exit=0; gl=legacy-gl exit=0"), [])
        # The parser checks syntax, not executable existence or prior execution.
        self.assertEqual(gate.check_capability_verification(
            paths, "Verified: vulkan=fictional-command exit=0"), [])

    def test_missing_failed_or_empty_verification_is_rejected(self):
        paths = ["Engine/Shader/Slang/World.slang"]
        for message in ("", "Verified: tested", "Verified: vulkan=./ya run HelloMaterial exit=1",
                        "Verified: vulkan= exit=0", "Verified: exempt\nnext paragraph",
                        "Verified:\nvulkan=./ya run HelloMaterial exit=0",
                        "Verified: vulkan=run exit=1; gl=run exit=0"):
            with self.subTest(message=message):
                self.assertTrue(gate.check_capability_verification(paths, message))
        self.assertEqual(gate.check_capability_verification(
            paths, "Verified: exempt comments only; no executable behavior changed"), [])

    def test_markdown_in_gpu_directory_does_not_need_runtime_attestation(self):
        self.assertEqual(gate.check_capability_verification(
            ["Engine/Source/Framework/RHI/README.md"], "[docs] explain usage"), [])

    def test_staged_and_range_modes_both_reject_missing_gpu_attestation(self):
        self.stage("Engine/Source/Framework/Render/Render2D/Upload.cpp")
        self.assertEqual(gate.main(["--staged", "--message", "[render] retain upload"]), 1)
        self.git("commit", "-q", "-m", "[render] retain upload")
        self.assertEqual(gate.run_range(f"{self.base}..HEAD"), 1)

    def test_index_only_mode_does_not_judge_stale_commit_message(self):
        self.stage("Engine/Shader/Slang/World.slang")
        self.assertEqual(gate.main(["--staged"]), 0)

    def test_each_instruction_adapter_triggers_structural_lint(self):
        for path in ("AGENTS.md", "CLAUDE.md", ".cursor/agents/worker.md",
                     ".github/copilot-instructions.md", ".agents/skills/example/SKILL.md"):
            with self.subTest(path=path), mock.patch.object(gate.launch, "probe") as run:
                run.return_value.returncode = 1
                run.return_value.stdout = "broken guidance link\n"
                run.return_value.stderr = ""
                self.assertTrue(gate.lint_docs([path]))
                run.assert_called_once()

    def test_entry_point_mode_still_blocks_nonexecutable_script(self):
        self.stage("Script/agent/example.py")
        self.git("update-index", "--chmod=-x", "Script/agent/example.py")
        self.assertEqual(gate.main(["--staged", "--message", "[tools] add entry"]), 1)
        self.git("update-index", "--chmod=+x", "Script/agent/example.py")
        self.assertEqual(gate.main(["--staged", "--message", "[tools] add entry"]), 0)


    def test_new_typedef_fails_and_using_passes(self):
        path = "Engine/Source/Framework/Core/Example.cpp"
        self.stage(path, "typedef int Handle;\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] add handle"]), 1)
        self.stage(path, "using Handle = int;\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] add handle"]), 0)

    def test_bare_todo_fails_and_owned_todo_passes(self):
        path = "Engine/Source/Framework/Core/Example.cpp"
        self.stage(path, "// TODO: fix later\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] add thing"]), 1)
        self.stage(path, "// TODO(#42): fix later\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] add thing"]), 0)

    def test_manual_reflection_in_cpp_fails_and_in_header_passes(self):
        cpp = "Engine/Source/Framework/Core/Material.cpp"
        header = "Engine/Source/Framework/Core/Private/Registration.h"
        self.stage(cpp, "void ensure() { FPhongFamilyParams::__ensure_reflection_registered(); }\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] register params"]), 1)
        self.git("rm", "-q", "--cached", "--", cpp)
        self.stage(header, "template <class RefT> void ensure() { RefT::__ensure_reflection_registered(); }\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] register params"]), 0)

    def test_ui_attach_in_sections_fails_and_in_shell_passes(self):
        section = "Engine/Source/Applications/GameEditor/UI/Sections/EditorMeshRendererSection.cpp"
        shell = "Engine/Source/Applications/GameEditor/UI/Shell/EditorSurface.cpp"
        self.stage(section, "ui::attach(tree, *row, child);\n")
        self.assertEqual(gate.main(["--staged", "--message", "[editor] add row"]), 1)
        self.git("rm", "-q", "--cached", "--", section)
        self.stage(shell, "(void)ui::attach(*_tree, root.release(), slot);\n")
        self.assertEqual(gate.main(["--staged", "--message", "[editor] mount surface"]), 0)

    def test_new_public_header_must_be_indexed(self):
        (self.root / ".agents" / "code-index").mkdir(parents=True)
        header = "Engine/Source/Framework/Core/0_include/Core/NewThing.h"
        self.stage(header, "#pragma once\n")
        self.assertEqual(gate.main(["--staged", "--message", "[core] add new thing"]), 1)
        (self.root / ".agents" / "code-index" / "core.md").write_text(
            "| thing | [NewThing.h](../../" + header + ") |\n", encoding="utf-8")
        self.assertEqual(gate.main(["--staged", "--message", "[core] add new thing"]), 0)

    def test_directory_rename_is_not_a_new_public_header(self):
        # A pure rename re-lints nothing: content is byte-identical, so the new path
        # must not be judged as a new public header or as added lines.
        old = "Engine/Source/Framework/Core/include/Core/Moved.h"
        self.stage(old, "#pragma once\n")
        self.git("commit", "-q", "-m", "[core] add moved thing")
        new = "Engine/Source/Framework/Core/0_include/Core/Moved.h"
        (self.root / new).parent.mkdir(parents=True, exist_ok=True)
        self.git("mv", old, new)
        self.assertEqual(gate.main(["--staged", "--message", "[core] move header roots"]), 0)

    def test_range_audits_added_lines(self):
        self.stage("Engine/Source/Framework/Core/Example.cpp", "typedef int Handle;\n")
        self.git("commit", "-q", "-m", "[core] add handle")
        self.assertEqual(gate.run_range(f"{self.base}..HEAD"), 1)

    def test_worktree_mode_judges_unstaged_edits_and_untracked_sources(self):
        path = "Engine/Source/Framework/Core/Example.cpp"
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text("typedef int Handle;\n", encoding="utf-8")
        self.assertEqual(gate.main(["--worktree"]), 1)
        target.write_text("using Handle = int;\n", encoding="utf-8")
        self.assertEqual(gate.main(["--worktree"]), 0)
        untracked = "Engine/Source/Framework/Core/New.cpp"
        (self.root / untracked).write_text("// TODO: fix later\n", encoding="utf-8")
        self.assertEqual(gate.main(["--worktree"]), 1)

    def test_warn_status_reports_without_blocking(self):
        # The deadlock valve: a wrong rule is demoted by a data change, and the commit that
        # carries the demotion is still judged only on its added lines.
        self.stage("Engine/Source/Framework/Core/Example.cpp", "typedef int Handle;\n")
        original = gate.RULES["typedef"]
        gate.RULES["typedef"] = dataclasses.replace(original, status="warn")
        try:
            self.assertEqual(gate.main(["--staged", "--message", "[core] add handle"]), 0)
        finally:
            gate.RULES["typedef"] = original

    def test_list_rules_names_the_lifecycle(self):
        out = self.enterContext(contextlib.redirect_stdout(io.StringIO()))
        self.assertEqual(gate.main(["--list-rules"]), 0)
        text = out.getvalue()
        self.assertIn("typedef", text)
        self.assertIn("waiver", text)
        self.assertIn("deadlock", text)


if __name__ == "__main__":
    unittest.main()
