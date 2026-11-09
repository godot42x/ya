"""Pure Python regressions for strict Lua self-test result validation."""

from __future__ import annotations

import contextlib
import io
import re
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import companion_selftest
import equipment
import party_growth
import quest_selftest
from selftest_results import parse_selftest_results

SUITES = (
    (companion_selftest, "CompanionSelfTest"),
    (quest_selftest, "QuestSelfTest"),
    (party_growth, "PartySelfTest"),
    (equipment, "EquipmentSelfTest"),
)
from ya_tools.paths import REPO_ROOT as ROOT


def passing_log(suite, tags):
    return "\n".join(f"[20:00:00] [info] {suite} {tag} OK " for tag in sorted(tags))


class SelftestResultsTests(unittest.TestCase):
    def test_expected_tags_match_all_lua_reports(self):
        for module, suite in SUITES:
            with self.subTest(suite=suite):
                source = ROOT / "Example/2DRpgPrototype/Content/Scripts" / f"{suite}.lua"
                tags = re.findall(r'\breport\(\s*"([^"]+)"', source.read_text(encoding="utf-8"))
                self.assertEqual(len(tags), len(set(tags)))
                self.assertEqual(module.EXPECTED_TAGS, frozenset(tags))

    def test_complete_logs_pass_with_optional_detail_and_prefix(self):
        for module, suite in SUITES:
            for detail in ("", " ", " value=42"):
                with self.subTest(suite=suite, detail=detail):
                    text = "\n".join(
                        f"[info] {suite} {tag} OK{detail}" for tag in module.EXPECTED_TAGS
                    )
                    results = parse_selftest_results(text, suite, module.EXPECTED_TAGS)
                    self.assertEqual(results, dict.fromkeys(module.EXPECTED_TAGS, "OK"))

    def test_fail_is_rejected_with_or_without_detail(self):
        for module, suite in SUITES:
            tag = sorted(module.EXPECTED_TAGS)[0]
            for detail in ("", " ", " expected=42"):
                with self.subTest(suite=suite, detail=detail):
                    text = passing_log(suite, module.EXPECTED_TAGS).replace(
                        f"{tag} OK ", f"{tag} FAIL{detail}"
                    )
                    with self.assertRaisesRegex(ValueError, f"failed checks: .*{tag} FAIL"):
                        parse_selftest_results(text.strip(), suite, module.EXPECTED_TAGS)

    def test_bare_fail_at_end_of_file_is_rejected_after_strip(self):
        text = "[info] Suite one OK detail\n[info] Suite two FAIL \n".strip()
        with self.assertRaisesRegex(ValueError, "failed checks: .*two FAIL"):
            parse_selftest_results(text, "Suite", {"one", "two"})

    def test_empty_and_partial_logs_are_rejected(self):
        for module, suite in SUITES:
            ordered = sorted(module.EXPECTED_TAGS)
            for count in range(len(ordered)):
                tags = ordered[:count]
                with self.subTest(suite=suite, tags=tags):
                    with self.assertRaisesRegex(ValueError, "missing tags:"):
                        parse_selftest_results(passing_log(suite, tags), suite, module.EXPECTED_TAGS)

    def test_duplicate_results_are_rejected_even_when_both_pass(self):
        for module, suite in SUITES:
            tag = sorted(module.EXPECTED_TAGS)[0]
            with self.subTest(suite=suite):
                text = passing_log(suite, module.EXPECTED_TAGS) + f"\n{suite} {tag} OK"
                with self.assertRaisesRegex(ValueError, f"duplicate tags: {tag}"):
                    parse_selftest_results(text, suite, module.EXPECTED_TAGS)

    def test_later_ok_cannot_hide_fail(self):
        text = "Suite one FAIL\nSuite one OK"
        with self.assertRaisesRegex(ValueError, "failed checks:.*duplicate tags: one"):
            parse_selftest_results(text, "Suite", {"one"})

    def test_unknown_tags_are_rejected(self):
        for module, suite in SUITES:
            for status in ("OK", "FAIL"):
                with self.subTest(suite=suite, status=status):
                    text = passing_log(suite, module.EXPECTED_TAGS) + f"\n{suite} unexpected {status}"
                    with self.assertRaisesRegex(ValueError, "unknown tags: unexpected"):
                        parse_selftest_results(text, suite, module.EXPECTED_TAGS)

    def test_other_suites_and_script_paths_are_ignored(self):
        text = "OtherSuite one FAIL\nNotSuite one FAIL\nSuite.lua one FAIL\nSuite one OK"
        self.assertEqual(parse_selftest_results(text, "Suite", {"one"}), {"one": "OK"})

    def test_status_is_a_complete_token(self):
        for status in ("OKAY", "FAILURE"):
            with self.subTest(status=status):
                with self.assertRaisesRegex(ValueError, "missing tags: one"):
                    parse_selftest_results(f"Suite one {status}", "Suite", {"one"})

    def test_whitespace_separators_and_crlf(self):
        self.assertEqual(
            parse_selftest_results("[info] Suite\tone\tOK\r\n", "Suite", {"one"}),
            {"one": "OK"},
        )

    def test_empty_expected_contract_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "expected tags must not be empty"):
            parse_selftest_results("", "Suite", set())

    def test_all_entry_points_enforce_shared_parser_without_game(self):
        for module, suite in SUITES:
            complete = passing_log(suite, module.EXPECTED_TAGS)
            tag = sorted(module.EXPECTED_TAGS)[0]
            cases = (
                (complete, None),
                ("", "missing tags:"),
                (passing_log(suite, {tag}), "missing tags:"),
                (complete.replace(f"{tag} OK ", f"{tag} FAIL"), "failed checks:"),
                (complete + f"\n{suite} {tag} OK", "duplicate tags:"),
                (complete + f"\n{suite} unexpected OK", "unknown tags:"),
            )
            for text, error in cases:
                with self.subTest(suite=suite, error=error), contextlib.ExitStack() as stack:
                    log = Mock()
                    log.read_text.return_value = text
                    stack.enter_context(patch.object(module, "start_with_port", return_value=(1234, log)))
                    stack.enter_context(patch.object(module.time, "sleep"))
                    stack.enter_context(patch.object(module.rpg, "call"))
                    stop = stack.enter_context(patch.object(module.rpg, "stop"))
                    stack.enter_context(patch.object(module.rpg, "tap"))
                    stack.enter_context(patch.object(module.rpg, "wait_until", side_effect=[
                        True, True, ["Iron Sword"], ("Iron Sword", "ATK 13", 13), 10,
                    ]))
                    if module is equipment:
                        stack.enter_context(patch.object(module, "text_of", return_value="ATK 10"))
                    output = stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
                    if error:
                        with self.assertRaisesRegex(SystemExit, error):
                            module.main()
                        self.assertNotIn("checks passed)", output.getvalue())
                        self.assertNotIn("UI equip/unequip passed)", output.getvalue())
                    else:
                        module.main()
                        self.assertIn(str(len(module.EXPECTED_TAGS)), output.getvalue())
                    stop.assert_called_once_with()


if __name__ == "__main__":
    unittest.main()
