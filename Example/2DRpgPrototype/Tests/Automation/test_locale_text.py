"""Localization guards: one source language, one dictionary, no silent gaps."""
import json
import re
import sys
import unittest
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT
CONTENT = ROOT / "Example/2DRpgPrototype/Content"
DICTIONARY = CONTENT / "Locale" / "zh.json"
# Language names are shown in their own script on purpose, so they are not
# translations; everything else has to go through the dictionary.
SELF_NAMES = {"中文", "English"}
CJK = re.compile(r"[\u4e00-\u9fff]")
TR_LITERAL = re.compile(r'Locale\.tr\(\s*"((?:[^"\\]|\\.)*)"\s*\)')
HINT_LITERAL = re.compile(r'showHint\(\s*"((?:[^"\\]|\\.)*)"\s*\)')


def lua_strings(text: str) -> list[str]:
    """Every string literal in a Lua source, comments excluded.

    A comment may be written in any language; a literal is what the player can
    read, so only literals are policed.
    """
    out: list[str] = []
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if text.startswith("--", i):
            if text.startswith("--[[", i):
                end = text.find("]]", i + 4)
                i = n if end < 0 else end + 2
            else:
                end = text.find("\n", i)
                i = n if end < 0 else end
            continue
        if ch in "\"'":
            quote, i, buf = ch, i + 1, []
            while i < n:
                if text[i] == "\\":
                    buf.append(text[i:i + 2]); i += 2; continue
                if text[i] == quote:
                    break
                buf.append(text[i]); i += 1
            out.append("".join(buf)); i += 1; continue
        if text.startswith("[[", i):
            end = text.find("]]", i + 2)
            out.append(text[i + 2:n if end < 0 else end])
            i = n if end < 0 else end + 2; continue
        i += 1
    return out


def lua_files():
    return sorted(CONTENT.rglob("*.lua"))


class DictionaryTest(unittest.TestCase):
    def setUp(self):
        self.entries = json.loads(DICTIONARY.read_text(encoding="utf-8"))

    def test_dictionary_is_non_empty_and_complete(self):
        self.assertTrue(self.entries, "the zh dictionary is empty")
        blank = [key for key, value in self.entries.items() if not str(value).strip()]
        self.assertEqual(blank, [], "an empty translation is worse than a missing one")

    def test_every_translated_literal_has_an_entry(self):
        missing = []
        for path in lua_files():
            text = path.read_text(encoding="utf-8")
            for match in TR_LITERAL.finditer(text):
                key = match.group(1)
                if key not in self.entries:
                    missing.append((path.name, key))
        self.assertEqual(missing, [], "add these to Content/Locale/zh.json")

    def test_hint_literals_have_entries(self):
        # Battle pushes hint text as English and the HUD translates it at the
        # boundary, so the literals live in the controller, not in the panel.
        missing = []
        for path in lua_files():
            text = path.read_text(encoding="utf-8")
            for match in HINT_LITERAL.finditer(text):
                key = match.group(1)
                if key and key not in self.entries:
                    missing.append((path.name, key))
        self.assertEqual(missing, [], "add these to Content/Locale/zh.json")


class SourceLanguageTest(unittest.TestCase):
    def test_content_literals_are_english(self):
        leaks = []
        for path in sorted(CONTENT.rglob("*.lua")) + sorted(CONTENT.rglob("*.json")):
            if "Locale" in path.parts:
                continue
            text = path.read_text(encoding="utf-8", errors="ignore")
            literals = lua_strings(text) if path.suffix == ".lua" else [text]
            for literal in literals:
                if literal in SELF_NAMES:
                    continue
                if CJK.search(literal):
                    leaks.append((str(path.relative_to(ROOT)), literal[:60]))
                    break
        self.assertEqual(leaks, [], "author source text in English; translate in zh.json")


if __name__ == "__main__":
    unittest.main()
