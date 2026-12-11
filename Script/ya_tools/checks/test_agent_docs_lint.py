"""Exercise code-map navigation against a small real filesystem."""
from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest import mock

from ya_tools.checks import ya_agent_docs_lint as lint


class DocsLintFixture(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="ya-code-index-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.index = self.root / ".agents" / "code-index"
        self.index.mkdir(parents=True)
        self.source = self.root / "Engine" / "Source"
        self.source.mkdir(parents=True)
        (self.source / "Value.h").write_text("#pragma once\n", encoding="utf-8")
        (self.source / "With Space.cpp").write_text("// source\n", encoding="utf-8")
        self.enterContext(mock.patch.multiple(
            lint, ROOT=str(self.root), AGENT=str(self.root / ".agents"),
            CODE_INDEX=str(self.index), SKILLS=str(self.root / ".agents" / "skills"),
            PROPOSALS=str(self.root / ".agents" / "proposal"),
            MEMORIES=str(self.root / ".agents" / "memories"),
            ARCHITECT=str(self.root / ".agents" / "architect"),
        ))
        self.page("README.md", "[Core](core.md)\n")
        self.page("core.md", "[Value](../../Engine/Source/Value.h)\n")

    def page(self, name, text):
        (self.index / name).write_text(text, encoding="utf-8")

    def issues(self):
        violations = []
        lint.check_code_index(violations)
        return violations


class CodeIndexLintTest(DocsLintFixture):
    def test_existing_sources_directories_and_quoted_spaces_pass(self):
        self.page("core.md", "[Value](../../Engine/Source/Value.h)\n"
                  "[Directory](../../Engine/Source/)\n"
                  "[Spaced source](<../../Engine/Source/With Space.cpp>)\n"
                  "[Return](README.md#core)\n")
        self.assertEqual(self.issues(), [])

    def test_missing_source_is_reported(self):
        self.page("core.md", "[Missing](../../Engine/Source/Missing.cpp)\n")
        issues = self.issues()
        self.assertEqual(len(issues), 1, issues)
        self.assertIn("Missing.cpp", issues[0])

    def test_repository_relative_link_cannot_hide_invalid_document_link(self):
        self.page("core.md", "[Value](Engine/Source/Value.h)\n")
        self.assertEqual(len(self.issues()), 1)

    def test_absolute_paths_are_rejected_even_when_the_source_exists(self):
        for target in (str(self.source / "Value.h"), "C:/checkout/Value.h"):
            with self.subTest(target=target):
                self.page("core.md", f"[Value](<{target}>)\n")
                issues = self.issues()
                self.assertEqual(len(issues), 1, issues)
                self.assertIn("absolute path", issues[0])

    def test_ordinary_docs_keep_repository_relative_links_and_report_missing_windows_docs(self):
        (self.source / "Guide.md").write_text("# Guide\n", encoding="utf-8")
        self.page("ordinary.md", "[Guide](Engine/Source/Guide.md)\n"
                  "[Missing](C:/ya-code-index-missing/Guide.md)\n")
        violations = []
        lint.check_file_links(str(self.index / "ordinary.md"), violations)
        self.assertEqual(len(violations), 1, violations)
        self.assertIn("C:/ya-code-index-missing/Guide.md", violations[0])
        self.assertIn("not found", violations[0])

    def test_a_disconnected_cycle_does_not_make_pages_reachable(self):
        self.page("orphan-a.md", "[B](orphan-b.md)\n")
        self.page("orphan-b.md", "[A](orphan-a.md)\n")
        issues = self.issues()
        self.assertEqual(len(issues), 2, issues)
        self.assertTrue(all("unreachable" in issue for issue in issues))

    def test_a_nested_module_is_reachable_through_its_parent(self):
        (self.index / "core").mkdir()
        self.page("core/details.md", "[Value](../../../Engine/Source/Value.h)\n")
        self.page("core.md", "[Details](core/details.md)\n")
        self.assertEqual(self.issues(), [])

    def test_missing_entry_is_reported(self):
        (self.index / "README.md").unlink()
        self.assertEqual(self.issues(), ["code-index: missing code-index/README.md entry"])

    def test_existing_size_and_line_reference_rules_cover_code_maps(self):
        self.page("core.md", "Value.cpp:123\n" + "content\n" * lint.MAX_LINES)
        violations, warnings = [], []
        lint.check_sizes(violations, warnings)
        lint.check_line_refs(violations)
        self.assertEqual(len(violations), 2, violations)
        self.assertTrue(any(issue.startswith("size:") for issue in violations))
        self.assertTrue(any(issue.startswith("line-ref:") for issue in violations))


class InstructionSurfaceLintTest(DocsLintFixture):
    def adapter(self, path, text):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")
        return target

    def test_cursor_and_copilot_dead_script_paths_are_found(self):
        for path in (".cursor/agents/worker.md", ".github/copilot-instructions.md"):
            with self.subTest(path=path):
                target = self.adapter(path, "```bash\nuv run python Script/absent.py\n```\n")
                issues = []
                lint.check_script_paths(issues)
                self.assertEqual(len(issues), 1, issues)
                self.assertIn("Script/absent.py", issues[0])
                target.unlink()

    def test_adapter_links_and_bare_interpreters_are_checked(self):
        target = self.adapter(".cursor/agents/worker.md",
                              "[Bad](../../.agents/skills/missing/SKILL.md)\n"
                              "```bash\npython3 Script/task.py\n```\n")
        issues = []
        lint.check_links(issues)
        self.assertEqual(len(issues), 1, issues)
        self.assertIn("missing/SKILL.md", issues[0])
        issues = []
        lint.check_system_python(issues)
        self.assertEqual(len(issues), 1, issues)
        target.write_text("[Root](../../AGENTS.md)\n", encoding="utf-8")
        self.adapter("AGENTS.md", "[Skills](.agents/skills/AGENTS.md)\n")
        self.adapter(".agents/skills/AGENTS.md", "# Skills\n")
        issues = []
        lint.check_links(issues)
        self.assertEqual(issues, [])

    def test_entry_routing_checks_real_pointer_not_an_old_priority_marker(self):
        self.adapter("AGENTS.md", "[Skills](.agents/skills/AGENTS.md)\n")
        target = self.adapter(".cursor/agents/worker.md", "# Work independently\n")
        issues = []
        lint.check_entry_routing(issues)
        self.assertEqual(len(issues), 1, issues)
        self.assertIn(".cursor/agents/worker.md", issues[0])
        target.write_text("[Root](../../AGENTS.md)\n", encoding="utf-8")
        self.adapter("CLAUDE.md", "@AGENTS.md\n")
        issues = []
        lint.check_entry_routing(issues)
        self.assertEqual(issues, [])


class EntryBudgetLintTest(DocsLintFixture):
    def entry(self, text):
        (self.root / "AGENTS.md").write_text(text, encoding="utf-8")

    def issues(self):
        violations = []
        lint.check_entry_budget(violations)
        return violations

    def test_flat_entry_within_budget_passes(self):
        self.entry("# Root\n\n## One\n" + "- rule\n" * 10
                   + "\n## Two\n" + "- rule\n" * 10)
        self.assertEqual(self.issues(), [])

    def test_topic_dump_over_total_budget_is_rejected(self):
        self.entry("# Root\n" + "- detail\n" * 100)
        issues = self.issues()
        self.assertEqual(len(issues), 1, issues)
        self.assertIn("101 lines", issues[0])
        self.assertIn("skill reference", issues[0])

    def test_one_section_over_budget_is_rejected(self):
        self.entry("# Root\n\n## 项目记忆\n" + "- detail\n" * 30)
        issues = self.issues()
        self.assertEqual(len(issues), 1, issues)
        self.assertIn("`## 项目记忆`", issues[0])
        self.assertIn("31 lines", issues[0])

    def test_headings_inside_fences_do_not_hide_an_over_budget_section(self):
        self.entry("# Root\n\n## One\n" + "- rule\n" * 20
                   + "```bash\n## not a section\n```\n" + "- rule\n" * 5)
        issues = self.issues()
        self.assertEqual(len(issues), 1, issues)
        self.assertIn("`## One`", issues[0])

    def test_missing_entry_is_reported(self):
        self.assertEqual(self.issues(), ["entry: missing root AGENTS.md"])


if __name__ == "__main__":
    unittest.main()
