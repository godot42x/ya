#!/usr/bin/env python3
"""Self-tests for the per-checkout object cache: where it is, what it costs, what trim keeps.

The questions are not "does a compile hit the cache" -- that needs a real build. They are the ones
a budget depends on: is a size parsed the way a user writes it, does trim delete the OLDEST objects
first, does it leave the entries a running build may be reading, does a directory that does not look
like xmake's cache stay untouched, and does each checkout end up with its own cache rather than one
shared cache the lanes fight over.

    uv run --python 3.12 python Script/ya_tools/build/test_cache.py
    cd Script && uv run --python 3.12 python -m unittest ya_tools.build.test_cache
"""

from __future__ import annotations

import contextlib
import io
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

SCRIPT_DIR = Path(__file__).resolve().parents[2]
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from ya_cli import xmake as cli_xmake  # noqa: E402
from ya_tools.build import cache  # noqa: E402

GIB = 1024 ** 3
MIB = 1024 ** 2


def make_entry(root: Path, index: int, size: int, mtime: float) -> Path:
    """One cache object with its diagnostics sibling, at a controlled age."""
    name = f"{index:032x}"
    shard = root / name[:2]
    shard.mkdir(parents=True, exist_ok=True)
    path = shard / name
    path.write_bytes(b"x" * size)
    os.utime(path, (mtime, mtime))
    diag = path.with_name(name + cache.DIAG_SUFFIX)
    diag.write_text("diagnostics", encoding="utf-8")
    os.utime(diag, (mtime, mtime))
    return path


def write_conf(checkout: Path, body: str) -> None:
    conf = checkout / ".xmake" / "macosx" / "arm64" / "xmake.conf"
    conf.parent.mkdir(parents=True, exist_ok=True)
    conf.write_text("{\n" + body + "\n}\n", encoding="utf-8")


class BudgetParsing(unittest.TestCase):
    def test_units_a_user_writes(self) -> None:
        self.assertEqual(cache.parse_budget("10G"), 10 * GIB)
        self.assertEqual(cache.parse_budget("512M"), 512 * MIB)
        self.assertEqual(cache.parse_budget("1.5g"), 3 * GIB // 2)
        self.assertEqual(cache.parse_budget("0"), 0)
        self.assertEqual(cache.parse_budget(" 10GiB "), 10 * GIB)
        self.assertEqual(cache.parse_budget("2048"), 2048)

    def test_refuses_instead_of_guessing(self) -> None:
        for text in ("ten", "10X", "", "G", "10 G G"):
            with self.assertRaises(ValueError):
                cache.parse_budget(text)

    def test_environment_is_the_override(self) -> None:
        self.assertEqual(cache.budget_bytes({cache.BUDGET_ENV: "2G"}), 2 * GIB)
        self.assertEqual(cache.budget_bytes({}), cache.DEFAULT_BUDGET)


class CacheLocation(unittest.TestCase):
    """Each checkout keeps its own cache: xmake's default, read from that checkout's config."""

    def test_default_is_the_checkout_build_dir(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            self.assertEqual(cache.cache_dir(checkout), checkout / "build" / ".build_cache")

    def test_a_configured_builddir_moves_it(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            write_conf(checkout, 'builddir = "build-lane",')
            self.assertEqual(cache.cache_dir(checkout), checkout / "build-lane" / ".build_cache")

    def test_an_absolute_builddir_is_taken_as_is(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            write_conf(checkout, 'builddir = "/elsewhere/build-x",')
            self.assertEqual(cache.cache_dir(checkout), Path("/elsewhere/build-x/.build_cache"))

    def test_an_explicit_ccachedir_wins_because_that_is_what_gets_filled(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            write_conf(checkout, 'builddir = "build",\n    ccachedir = "/tmp/shared-elsewhere",')
            self.assertEqual(cache.cache_dir(checkout), Path("/tmp/shared-elsewhere"))

    def test_two_checkouts_never_share_one_cache(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            first = Path(directory) / "a"
            second = Path(directory) / "b"
            for checkout in (first, second):
                checkout.mkdir()
            self.assertNotEqual(cache.cache_dir(first), cache.cache_dir(second))
            self.assertTrue(str(cache.cache_dir(first)).startswith(str(first)))


class Entries(unittest.TestCase):
    def test_counts_objects_not_diagnostics(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            make_entry(root, 1, 10, time.time())
            make_entry(root, 2, 20, time.time())
            (root / "notes.txt").write_text("not a cache key", encoding="utf-8")
            (root / "..DS_Store").write_text("junk", encoding="utf-8")
            total, count = cache.measure(root)
            self.assertEqual((total, count), (30, 2))

    def test_a_foreign_directory_yields_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "keep-me").mkdir()
            (root / "keep-me" / "important.bin").write_bytes(b"data" * 100)
            self.assertEqual(cache.measure(root), (0, 0))
            result = cache.trim(root, 0, now=time.time() + cache.FRESH_SECONDS + 1)
            self.assertEqual(result.deleted, 0)
            self.assertTrue((root / "keep-me" / "important.bin").exists())


class Trim(unittest.TestCase):
    def test_deletes_oldest_until_it_fits(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            base = time.time() - 10 * 86400
            paths = [make_entry(root, index, MIB, base + index) for index in range(4)]
            # 4 MiB total, 2 MiB budget: the two oldest go, with their diagnostics siblings.
            result = cache.trim(root, 2 * MIB, now=base + 86400, fresh_seconds=0)
            self.assertEqual(result.deleted, 2)
            self.assertEqual(result.kept, 2 * MIB)
            self.assertFalse(paths[0].exists())
            self.assertFalse(paths[1].exists())
            self.assertFalse(paths[0].with_name(paths[0].name + cache.DIAG_SUFFIX).exists())
            self.assertTrue(paths[2].exists())
            self.assertTrue(paths[3].exists())

    def test_within_budget_is_a_no_op(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            make_entry(root, 1, MIB, time.time() - 86400)
            result = cache.trim(root, 10 * GIB, now=time.time(), fresh_seconds=0)
            self.assertEqual((result.freed, result.deleted), (0, 0))
            self.assertEqual(cache.measure(root), (MIB, 1))

    def test_never_deletes_what_a_live_build_may_be_reading(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            make_entry(root, 1, MIB, time.time())
            # Budget 0 would mean "delete everything", but the single object is fresh.
            result = cache.trim(root, 0, fresh_seconds=cache.FRESH_SECONDS)
            self.assertEqual((result.deleted, result.fresh_skipped), (0, 1))
            self.assertEqual(result.kept, MIB)

    def test_dry_run_deletes_nothing_and_reports_the_same_numbers(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            base = time.time() - 10 * 86400
            for index in range(3):
                make_entry(root, index, MIB, base + index)
            result = cache.trim(root, MIB, now=base + 86400, fresh_seconds=0, dry_run=True)
            self.assertEqual(result.deleted, 2)
            self.assertEqual(cache.measure(root), (3 * MIB, 3))


class BuildHook(unittest.TestCase):
    def test_says_nothing_while_it_fits(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            root = cache.cache_dir(checkout)
            make_entry(root, 1, MIB, time.time() - 86400)
            with mock.patch.object(cache, "budget_bytes", return_value=GIB):
                self.assertIsNone(cache.enforce_budget(checkout))

    def test_reports_one_line_when_it_trims(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            root = cache.cache_dir(checkout)
            base = time.time() - 10 * 86400
            for index in range(3):
                make_entry(root, index, MIB, base + index)
            said: list[str] = []
            sink = type("Sink", (), {"write": lambda _self, text: said.append(text)})()
            with mock.patch.object(cache, "budget_bytes", return_value=MIB):
                result = cache.enforce_budget(checkout, stream=sink)
            self.assertIsNotNone(result)
            self.assertEqual(result.deleted, 2)
            self.assertTrue(said and said[0].startswith("[ya cache] "))

    def test_caching_disabled_by_a_zero_budget(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            checkout = Path(directory)
            make_entry(cache.cache_dir(checkout), 1, MIB, time.time() - 86400)
            with mock.patch.object(cache, "budget_bytes", return_value=0):
                self.assertIsNone(cache.enforce_budget(checkout))
            self.assertTrue(cache.entry_files(cache.cache_dir(checkout)))

    def test_trimming_one_checkout_leaves_the_other_alone(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            first = Path(directory) / "a"
            second = Path(directory) / "b"
            base = time.time() - 10 * 86400
            for checkout in (first, second):
                for index in range(3):
                    make_entry(cache.cache_dir(checkout), index, MIB, base + index)
            with mock.patch.object(cache, "budget_bytes", return_value=MIB):
                cache.enforce_budget(first, stream=io.StringIO())
            self.assertEqual(cache.measure(cache.cache_dir(second))[0], 3 * MIB)


class ConfigureWiring(unittest.TestCase):
    """The drift this module exists for: `xmake f -c` drops ccachedir, so both calls must agree.

    The default is now "no cache flag at all" -- the cache directory is xmake's own per-checkout
    default -- and the wiring test asserts that too: a flag re-introduced on one call only is the
    exact bug that made the cache look configured while it was not.
    """

    def _configure(self, config_args: list[str], *, budget: int = 10 * GIB) -> list[list[str]]:
        calls: list[list[str]] = []

        def fake_run(cmd: list[str], *, cwd=None) -> None:
            calls.append(list(cmd))

        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(cli_xmake, "run", fake_run), \
                mock.patch.object(cli_xmake, "WORKSPACE_ROOT", Path(directory)), \
                mock.patch.object(cli_xmake.lease, "held", lambda *a, **k: contextlib.nullcontext()), \
                mock.patch.object(cli_xmake.lease, "note_configure", lambda: None), \
                mock.patch.object(cli_xmake.service, "publish_debug_env", lambda **k: None), \
                mock.patch.object(cli_xmake.workspace, "pin_tail",
                                  lambda args, checkout=None: list(args)), \
                mock.patch.object(cache, "budget_bytes", return_value=budget):
            cli_xmake.apply_config("release", False, config_args)
        return [cmd for cmd in calls if cmd[:2] == ["xmake", "f"]]

    def test_the_default_forces_no_cache_directory(self) -> None:
        configures = self._configure([])
        self.assertEqual(len(configures), 2)
        for command in configures:
            self.assertFalse(any(arg.startswith("--ccachedir") for arg in command), command)

    def test_an_explicit_directory_is_kept_in_both_calls(self) -> None:
        configures = self._configure(["--ccachedir=/tmp/explicit"])
        self.assertEqual(len(configures), 2)
        for command in configures:
            self.assertIn("--ccachedir=/tmp/explicit", command)

    def test_caching_can_be_turned_off(self) -> None:
        for configures in (self._configure(["--ccache=n"]), self._configure([], budget=0)):
            for command in configures:
                self.assertIn("--ccache=n", command)
                self.assertFalse(any(arg.startswith("--ccachedir") for arg in command))

    def test_builddir_still_survives_the_reset(self) -> None:
        configures = self._configure(["--builddir=build-lane"])
        for command in configures:
            self.assertIn("--builddir=build-lane", command)


if __name__ == "__main__":
    unittest.main()
