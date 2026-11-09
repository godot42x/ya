"""Exercise real Git behavior in disposable repositories, without network access."""
from __future__ import annotations

import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import setup_submodules as setup


class SubmoduleSetupTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ya-submodule-setup-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.primary = self.root / "primary"
        self.repo = self.root / "worktree"
        for repo in (self.primary, self.repo):
            repo.mkdir()
            self.git(repo, "init", "-q")
            self.git(repo, "config", "user.name", "setup-test")
            self.git(repo, "config", "user.email", "setup-test@localhost")
        self.a = self.commit("a")
        self.b = self.commit("b")
        self.path = "Modules/data"
        self.checkout = self.repo / self.path
        self.checkout.parent.mkdir()
        self.pin(self.a)
        self.override = patch.object(setup, "REPO_ROOT", self.repo)
        self.override.start()
        self.addCleanup(self.override.stop)

    def git(self, repo, *args):
        return subprocess.run(["git", *args], cwd=repo, check=True,
                              text=True, capture_output=True).stdout.strip()

    def commit(self, value):
        (self.primary / "data").write_text(value)
        self.git(self.primary, "add", "data")
        self.git(self.primary, "commit", "-qm", value)
        return self.git(self.primary, "rev-parse", "HEAD")

    def pin(self, sha):
        self.git(self.repo, "update-index", "--add", "--cacheinfo",
                 f"160000,{sha},{self.path}")

    def configure(self):
        setup.ensure_submodule_worktree(self.path, self.primary)

    def test_independent_checkout_is_idempotent_and_follows_gitlink(self):
        self.configure()
        self.configure()
        self.assertFalse(self.checkout.is_symlink())
        self.assertEqual(self.git(self.checkout, "rev-parse", "HEAD"), self.a)
        self.assertEqual(self.git(self.primary, "rev-parse", "HEAD"), self.b)
        self.assertTrue((self.checkout / ".git").is_file())
        self.assertTrue(self.git(self.repo, "ls-files", "-v").startswith("H "))
        self.pin(self.b)
        self.configure()
        self.assertEqual((self.checkout / "data").read_text(), "b")

    def test_dirty_checkout_is_preserved(self):
        self.configure()
        (self.checkout / "data").write_text("local modification")
        self.pin(self.b)
        with self.assertRaisesRegex(RuntimeError, "dirty checkout"):
            self.configure()
        self.assertEqual((self.checkout / "data").read_text(), "local modification")
        self.assertEqual(self.git(self.checkout, "rev-parse", "HEAD"), self.a)

    def test_directory_link_is_rejected_without_touching_target(self):
        self.checkout.symlink_to(self.primary, target_is_directory=True)
        with self.assertRaisesRegex(RuntimeError, "directory link is unsupported"):
            self.configure()
        self.assertEqual((self.primary / "data").read_text(), "b")

    def test_non_git_payload_is_preserved(self):
        self.checkout.mkdir()
        sentinel = self.checkout / "local-file"
        sentinel.write_text("keep")
        with self.assertRaisesRegex(RuntimeError, "nonempty directory"):
            self.configure()
        self.assertEqual(sentinel.read_text(), "keep")

    def test_missing_tracked_file_is_rejected(self):
        self.configure()
        (self.checkout / "data").unlink()
        with self.assertRaisesRegex(RuntimeError, "missing tracked files"):
            self.configure()
        self.assertFalse((self.checkout / "data").exists())


if __name__ == "__main__":
    unittest.main()
