"""The probe must refuse a compile database that predates a configure decision.

What this pins: the difference between "the code broke" and "I read an old configure" is not something
the compile results can express -- both look like N translation units failing. So the refusal has to be
decided before any measurement, and it has to name the missing define and the command that fixes it.

Run: uv run --python 3.12 python Engine/Test/Integration/wasm/test_compile_probe_stale.py
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

PROBE_DIR = Path(__file__).resolve().parent
REPO = PROBE_DIR.parents[3]
PROBE = PROBE_DIR / "compile_probe.py"
DATABASE = REPO / "compile_commands.json"

sys.path.insert(0, str(PROBE_DIR))
import compile_probe  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process


def entry(command: str, directory: str = "/repo") -> dict:
    return {"directory": directory, "command": command, "file": "a.cpp"}


def edit_define(entries: list[dict], name: str, prefix: str = "") -> list[dict]:
    """The same database with one -D flag removed from every command (or prefixed back in).

    xmake writes either a `command` string or an `arguments` list; both shapes appear in one database,
    so both are handled here rather than by assuming the shape the current generator happens to use.
    """
    edited = []
    for item in entries:
        prefixes = ("-D" + name, "/D" + name)
        if isinstance(item.get("command"), str):
            kept = [token for token in item["command"].split()
                    if not token.lstrip('"').startswith(prefixes)]
            if prefix:
                kept.insert(0, prefix)
            item = {**item, "command": " ".join(kept)}
        elif isinstance(item.get("arguments"), list):
            kept = [token for token in item["arguments"] if not token.startswith(prefixes)]
            if prefix:
                kept.insert(0, prefix)
            item = {**item, "arguments": kept}
        edited.append(item)
    return edited


def without_define(entries: list[dict], name: str) -> list[dict]:
    return edit_define(entries, name)


class DatabaseStalenessTest(unittest.TestCase):
    """The decision itself, on entries built here -- no generated database required."""

    def test_missing_required_define_is_named_with_its_option_and_command(self) -> None:
        entries = [entry("clang++ -DYA_CAPABILITY_TIER=1 -c a.cpp -o a.o")]
        with tempfile.TemporaryDirectory() as tmp:
            database = Path(tmp) / "compile_commands.json"
            database.write_text("[]")
            lines = compile_probe.database_staleness(entries, database, repo=Path(tmp))
        self.assertEqual(len(lines), 1, lines)
        self.assertIn("compile_commands.json is stale (missing -DYA_SHARED from "
                      "ya_linkage); run: xmake project -k compile_commands", lines[0])

    def test_present_define_is_not_stale(self) -> None:
        entries = [entry("clang++ -DYA_SHARED=1 -c a.cpp -o a.o")]
        with tempfile.TemporaryDirectory() as tmp:
            database = Path(tmp) / "compile_commands.json"
            database.write_text("[]")
            self.assertEqual(compile_probe.database_staleness(entries, database, repo=Path(tmp)), [])

    def test_database_older_than_a_build_script_is_stale(self) -> None:
        entries = [entry("clang++ -DYA_SHARED=0 -c a.cpp -o a.o")]
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            database = tmp_path / "compile_commands.json"
            database.write_text("[]")
            (tmp_path / "xmake.lua").write_text("-- moved after the database was generated")
            os.utime(database, (1_000_000, 1_000_000))
            os.utime(tmp_path / "xmake.lua", (2_000_000, 2_000_000))
            lines = compile_probe.database_staleness(entries, database, repo=tmp_path)
        self.assertEqual(len(lines), 1, lines)
        self.assertIn("is older than", lines[0])
        self.assertIn("xmake.lua", lines[0])
        self.assertIn("xmake project -k compile_commands", lines[0])

    def test_database_older_than_a_module_build_script_is_stale(self) -> None:
        """A module's xmake.lua decides that target's sources; the root drivers never mention it.

        This is the gap that made the check lie in the other direction: touch
        Engine/Source/Framework/Core/xmake.lua (add a TU, gate a file) and a database generated before it
        still looks current to a driver-script-only scan, so the sweep measures the target as it was.
        """
        entries = [entry("clang++ -DYA_SHARED=0 -c a.cpp -o a.o")]
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            database = tmp_path / "compile_commands.json"
            database.write_text("[]")
            module_script = tmp_path / "Engine/Source/Framework/Core/xmake.lua"
            module_script.parent.mkdir(parents=True)
            module_script.write_text("-- added a translation unit after the database was generated")
            os.utime(database, (1_000_000, 1_000_000))
            os.utime(module_script, (2_000_000, 2_000_000))
            lines = compile_probe.database_staleness(entries, database, repo=tmp_path)
        self.assertEqual(len(lines), 1, lines)
        self.assertIn("Engine/Source/Framework/Core/xmake.lua", lines[0])
        self.assertIn("1 build input(s) moved", lines[0])

    def test_database_older_than_the_configure_is_stale(self) -> None:
        """Same sources, different flags: the database is a function of the remembered configure.

        `xmake f -m debug` (or a -c that resets the options) changes every command without touching a
        build script, so the configure record has to be an input as well.
        """
        entries = [entry("clang++ -DYA_SHARED=0 -c a.cpp -o a.o")]
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            database = tmp_path / "compile_commands.json"
            database.write_text("[]")
            configure = tmp_path / ".xmake/macosx/arm64/xmake.conf"
            configure.parent.mkdir(parents=True)
            configure.write_text("[mode]\n\tkind = debug\n")
            os.utime(database, (1_000_000, 1_000_000))
            os.utime(configure, (2_000_000, 2_000_000))
            lines = compile_probe.database_staleness(entries, database, repo=tmp_path)
        self.assertEqual(len(lines), 1, lines)
        self.assertIn(".xmake/macosx/arm64/xmake.conf", lines[0])

    def test_fingerprint_records_the_canary_values_only(self) -> None:
        entries = [entry("clang++ -DYA_SHARED=0 -DYA_CORE_API=YA_API_EXPORT -DOTHER=1 "
                         "-c a.cpp -o a.o")]
        fingerprint = compile_probe.configure_fingerprint(entries)
        self.assertEqual(fingerprint["defines"], {"YA_SHARED": ["0"]},
                         "a configure fingerprint is the canaries, not every define in the database")

    def test_fingerprint_records_the_configure_it_was_measured_in(self) -> None:
        # plat/arch/mode used to be invisible to the baseline, so a release run was compared against
        # numbers taken in debug and every target looked as though it had lost translation units.
        entries = [entry("clang++ -DYA_SHARED=1 "
                         "-c /repo/build/.objs/ya-rhi/macosx/arm64/release/obj/a.cpp.o ")]
        fingerprint = compile_probe.configure_fingerprint(entries)
        self.assertEqual(fingerprint["configure"],
                         {"plat": "macosx", "arch": "arm64", "mode": "release"})

    def test_fingerprint_distinguishes_the_two_linkage_models(self) -> None:
        multi = compile_probe.configure_fingerprint([entry("clang++ -DYA_SHARED=1")])
        single = compile_probe.configure_fingerprint([entry("clang++ -DYA_SHARED=0")])
        self.assertNotEqual(multi, single,
                            "a monolith build compiles different TUs; its baseline is not this one")


class ConfigureModeTest(unittest.TestCase):
    """Counts only compare inside one mode; the mode has to be part of the evidence."""

    @staticmethod
    def fingerprint(mode: str) -> dict:
        return {"defines": {"YA_SHARED": ["1"]},
                "configure": {"plat": "macosx", "arch": "arm64", "mode": mode}}

    @staticmethod
    def baseline(config: dict) -> dict:
        return {"surface": compile_probe.SURFACE, "emscripten": "6.0.13",
                "config": config, "held_out_targets": dict(compile_probe.HELD_OUT_TARGETS),
                "targets": {"ya-rhi": {"module": "RHI", "translation_units": 16,
                                         "compiles": 16, "known_failures": []}}}

    @staticmethod
    def rows(count: int) -> list[dict]:
        return [{"module": "RHI", "target": "ya-rhi", "held_out": False,
                 "tus": ["a.cpp"] * count, "failures": [], "flags": []}]

    def test_a_mode_change_is_refused_not_reported_as_a_shrunk_sweep(self) -> None:
        baseline = self.baseline(self.fingerprint("debug"))
        problems, stale, blocked = compile_probe.compare(self.rows(8), baseline, "6.0.13",
                                                          self.fingerprint("release"))
        self.assertEqual(problems, [], "a mode change is not a per-target finding")
        self.assertEqual(stale, [])
        self.assertTrue(blocked, "the two runs are different 口径 and must say so")
        joined = " ".join(blocked)
        self.assertIn("debug", joined)
        self.assertIn("release", joined)
        self.assertIn("./ya cfg --mode debug", joined)
        self.assertNotIn("swept before", joined)

    def test_the_same_mode_still_compares(self) -> None:
        baseline = self.baseline(self.fingerprint("debug"))
        problems, stale, blocked = compile_probe.compare(self.rows(16), baseline, "6.0.13",
                                                          self.fingerprint("debug"))
        self.assertEqual((problems, stale, blocked), ([], [], []))

    def test_a_pre_mode_baseline_is_read_as_the_mode_its_counts_came_from(self) -> None:
        # The checked-in baseline was written before the fingerprint recorded a mode. Its counts came
        # from a debug configure; comparing a debug run against it must not be refused, and a release
        # run must still be.
        legacy = self.baseline({"defines": {"YA_SHARED": ["1"]}})
        self.assertEqual(compile_probe.compare(self.rows(16), legacy, "6.0.13",
                                               self.fingerprint("debug"))[2], [])
        self.assertTrue(compile_probe.compare(self.rows(16), legacy, "6.0.13",
                                              self.fingerprint("release"))[2])


class GeneratedDatabaseTest(unittest.TestCase):
    """The same decision against a real database with the define stripped out."""

    @classmethod
    def setUpClass(cls) -> None:
        if not DATABASE.is_file():
            raise unittest.SkipTest(f"{DATABASE.name} not generated in this checkout")

    def fresh_entries(self) -> list[dict]:
        """The generated entries, with the required define ensured exactly once.

        The checkout the test runs in may hold a database generated before the define existed -- that is
        the defect this file is about -- so the fixture normalizes first instead of assuming the happy
        state, and then strips it back out.
        """
        entries = json.loads(DATABASE.read_text())
        return edit_define(entries, "YA_SHARED", prefix="-DYA_SHARED=1")

    def test_stripped_copy_is_refused_and_the_original_is_accepted(self) -> None:
        fresh = self.fresh_entries()
        self.assertIn("YA_SHARED", compile_probe.database_defines(fresh))
        stripped = without_define(fresh, "YA_SHARED")
        with tempfile.TemporaryDirectory() as tmp:
            database = Path(tmp) / "compile_commands.json"
            database.write_text("[]")
            # No build scripts beside it: this test is about the define, not about the clock.
            stale = compile_probe.database_staleness(stripped, database, repo=Path(tmp))
            restored = compile_probe.database_staleness(fresh, database, repo=Path(tmp))
        self.assertTrue(any("missing -DYA_SHARED" in line for line in stale), stale)
        self.assertEqual(restored, [], "the same database with the define back is accepted")

    def test_gate_refuses_the_stripped_copy_before_measuring_anything(self) -> None:
        stripped = without_define(self.fresh_entries(), "YA_SHARED")
        with tempfile.TemporaryDirectory() as tmp:
            stale_copy = Path(tmp) / "compile_commands.json"
            stale_copy.write_text(json.dumps(stripped))
            result = launch.run(
                [sys.executable, str(PROBE), "--gate", "--database", str(stale_copy)],
                cwd=REPO, capture_output=True, text=True, timeout=180)
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("refusing to measure a stale compile database", result.stdout)
        self.assertIn("missing -DYA_SHARED", result.stdout)
        self.assertNotIn("translation units broke", result.stdout)


class WindowsDatabaseTextTest(unittest.TestCase):
    def test_an_arguments_only_entry_names_its_target(self) -> None:
        item = {
            "directory": "D:\\checkout",
            "file": "a.cpp",
            "arguments": [
                "clang-cl",
                "/FoD:\\checkout\\build\\.objs\\ya-core\\windows\\x64\\debug\\a.obj",
                "/c", "a.cpp",
            ],
        }
        self.assertEqual(compile_probe.entry_target(item), "ya-core")
        self.assertIn("/FoD:\\checkout", compile_probe.entry_command(item))

    def test_depfile_keeps_drive_letters_and_escaped_spaces(self) -> None:
        text = ("D:\\checkout\\build\\a.obj: D:\\checkout\\Engine\\a.h "
                "C:\\Program\\ Files\\b.h\n")
        self.assertEqual(compile_probe.depfile_dependencies(text),
                         ["D:\\checkout\\Engine\\a.h", "C:\\Program Files\\b.h"])

    def test_engine_local_paths_compare_in_one_spelling(self) -> None:
        local = compile_probe.REPO.as_posix() + "/Engine/a.h"
        self.assertTrue(compile_probe.is_engine_local(local))
        self.assertFalse(compile_probe.is_engine_local("/third-party/a.h"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
