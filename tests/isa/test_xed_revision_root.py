# SPDX-License-Identifier: GPL-3.0-or-later
"""Test revision identity using real, disposable Git worktrees."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.import_xed import _git_revision
from tools.isa.xed_model import XedFormatError


@unittest.skipUnless(shutil.which("git"), "Git required")
class XedRevisionRootTests(unittest.TestCase):
    def git(self, root, *args):
        return subprocess.run(
            ["git", "-C", str(root), *args], check=True,
            text=True, capture_output=True, timeout=10,
        ).stdout.strip()

    def init_repo(self, root):
        root.mkdir()
        self.git(root, "init", "--object-format=sha1", "--template=")
        self.git(root, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                 "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-m", "fixture")
        return self.git(root, "rev-parse", "HEAD")

    def test_snapshot_inside_unrelated_repository_is_not_that_repository(self):
        with tempfile.TemporaryDirectory() as temp:
            parent = Path(temp) / "parent"
            self.init_repo(parent)
            snapshot = parent / "source-snapshot"
            snapshot.mkdir()
            self.assertIsNone(_git_revision(snapshot))
            nested = parent / "own-repo"
            expected = self.init_repo(nested)
            self.assertEqual(_git_revision(nested), expected)

    def test_linked_worktree_uses_its_own_metadata(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "original"
            expected = self.init_repo(root)
            linked = Path(temp) / "linked"
            self.git(root, "worktree", "add", "--detach", str(linked), expected)
            self.assertTrue((linked / ".git").is_file())
            self.assertEqual(_git_revision(linked), expected)

    def test_broken_metadata_or_unborn_head_fail_closed(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "broken"
            root.mkdir()
            (root / ".git").write_text("gitdir: nonexistent\n", encoding="utf-8")
            with self.assertRaises(XedFormatError):
                _git_revision(root)
            unborn = Path(temp) / "unborn"
            unborn.mkdir()
            self.git(unborn, "init", "--object-format=sha1", "--template=")
            with self.assertRaises(XedFormatError):
                _git_revision(unborn)


if __name__ == "__main__":
    unittest.main()
