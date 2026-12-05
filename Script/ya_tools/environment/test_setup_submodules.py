"""Exercise the installed submodule setup against real Git, without network access.

The lane fixture mirrors the field layout: a primary checkout owns a real submodule repository, and
the lane is a linked worktree whose index pins a gitlink. The lane's submodule is materialized
through setup_submodules.setup(), which delegates to ya_worktree.materialize_submodules, and each
lane keeps its own module store cloned from the primary checkout's copy.
"""
from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parents[2]
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from ya_tools import launch
from ya_tools.environment import setup_submodules as setup


class SubmoduleSetupTest(unittest.TestCase):
    rel = "Engine/Plugins/log.cc"

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ya-submodule-setup-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "source"
        self.primary = self.root / "primary"
        self.lane = self.root / "primary-wt-lane"
        for repo in (self.source, self.primary):
            repo.mkdir()
            self.git(repo, "init", "-q")
            self.git(repo, "config", "user.name", "setup-test")
            self.git(repo, "config", "user.email", "setup-test@localhost")

        self.a = self.commit(self.source, "a")
        self.b = self.commit(self.source, "b")
        (self.primary / "README").write_text("primary\n")
        self.git(self.primary, "add", "README")
        self.git(self.primary, "commit", "-qm", "primary")
        self.git(self.primary, "-c", "protocol.file.allow=always",
                 "submodule", "add", str(self.source), self.rel)
        self.git(self.primary, "commit", "-qm", "add submodule")
        self.git(self.primary, "worktree", "add", "--detach", str(self.lane), "HEAD")
        self.checkout = self.lane / self.rel
        self.pin(self.a)
        self.worktree = setup._materializer()

    def git(self, repo, *args):
        proc = launch.probe(["git", *args], cwd=str(repo))
        if proc.returncode != 0:
            raise RuntimeError("git %s failed: %s" % (" ".join(args), proc.stderr))
        return proc

    def commit(self, repo, value):
        (repo / "data").write_text(value)
        self.git(repo, "add", "data")
        self.git(repo, "commit", "-qm", value)
        return self.git(repo, "rev-parse", "HEAD").stdout.strip()

    def pin(self, sha):
        self.git(self.lane, "update-index", "--add", "--cacheinfo",
                 f"160000,{sha},{self.rel}")

    def configure(self):
        return setup.setup(self.lane)

    def lane_module_store(self) -> Path:
        admin = Path(self.git(self.lane, "rev-parse", "--path-format=absolute", "--git-dir")
                     .stdout.strip())
        return admin / "modules" / self.rel

    def test_independent_checkout_is_idempotent_and_follows_gitlink(self):
        self.assertEqual(self.configure(), 0)
        self.assertEqual(self.configure(), 0)
        self.assertFalse(self.checkout.is_symlink())
        self.assertEqual(self.git(self.checkout, "rev-parse", "HEAD").stdout.strip(), self.a)
        self.assertEqual(self.git(self.primary / self.rel, "rev-parse", "HEAD").stdout.strip(), self.b)
        self.assertTrue((self.checkout / ".git").is_file())
        status = self.git(self.lane, "ls-files", "-v", "--", self.rel).stdout.strip()
        self.assertTrue(status.startswith("H "), status)
        self.pin(self.b)
        self.assertEqual(self.configure(), 0)
        self.assertEqual((self.checkout / "data").read_text(encoding="utf-8"), "b")

    def test_lane_keeps_its_own_module_store(self):
        self.assertEqual(self.configure(), 0)
        store = self.lane_module_store()
        self.assertTrue(store.is_dir(), f"expected a lane-local module store at {store}")
        primary_store = self.primary / ".git" / "modules" / self.rel
        self.assertNotEqual(store.resolve(), primary_store.resolve())
        self.assertNotEqual((self.checkout / ".git").read_text(encoding="utf-8").strip(),
                            (self.primary / self.rel / ".git").read_text(encoding="utf-8").strip())
        self.assertEqual(self.worktree.remove_submodule_worktrees(self.lane), [])

    def test_dirty_checkout_is_preserved(self):
        self.assertEqual(self.configure(), 0)
        (self.checkout / "data").write_text("local modification")
        self.pin(self.b)
        message = self.worktree.materialize_submodule(self.lane, self.rel)
        self.assertIn("failed", message)
        self.assertEqual((self.checkout / "data").read_text(encoding="utf-8"), "local modification")
        self.assertEqual(self.git(self.checkout, "rev-parse", "HEAD").stdout.strip(), self.a)

    def test_directory_link_is_replaced_without_touching_target(self):
        self.assertEqual(self.configure(), 0)
        self.worktree.remove_tree(self.checkout)
        try:
            self.checkout.symlink_to(self.primary / self.rel, target_is_directory=True)
        except OSError as exc:
            self.skipTest(f"filesystem refuses symlinks: {exc}")
        self.assertEqual(self.configure(), 0)
        self.assertFalse(self.checkout.is_symlink())
        self.assertTrue((self.checkout / ".git").is_file())
        self.assertEqual((self.primary / self.rel / "data").read_text(encoding="utf-8"), "b")
        self.assertEqual((self.checkout / "data").read_text(encoding="utf-8"), "a")

    def test_stale_copy_is_replaced(self):
        self.assertEqual(self.configure(), 0)
        self.worktree.remove_tree(self.checkout)
        self.checkout.mkdir()
        sentinel = self.checkout / "local-file"
        sentinel.write_text("keep")
        self.assertEqual(self.configure(), 0)
        self.assertFalse(sentinel.exists())
        self.assertTrue((self.checkout / ".git").is_file())
        self.assertEqual((self.checkout / "data").read_text(encoding="utf-8"), "a")

    def test_missing_tracked_file_is_restored(self):
        self.assertEqual(self.configure(), 0)
        (self.checkout / "data").unlink()
        self.assertTrue(setup.missing_tracked_files(self.checkout))
        setup.ensure_submodules([self.rel], checkout=self.lane)
        self.assertEqual((self.checkout / "data").read_text(encoding="utf-8"), "a")


if __name__ == "__main__":
    unittest.main()
