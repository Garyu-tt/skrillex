# SPDX-License-Identifier: GPL-3.0-or-later
from __future__ import annotations

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.import_xed import _git_revision
from tools.isa.xed_model import XedFormatError


class XedGitRevisionTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("git"), "Git not installed")
    def test_checkout_worktree_and_plain_snapshot(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "checkout"
            root.mkdir()

            def git(*args: str) -> str:
                return subprocess.check_output(
                    ["git", "-C", str(root), *args], text=True,
                    stderr=subprocess.STDOUT,
                ).strip()

            git("init", "-q")
            git("-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-qm", "fixture")
            head = git("rev-parse", "HEAD")
            self.assertEqual(_git_revision(root), head)

            nested = root / "snapshot"
            nested.mkdir()
            plain = Path(tmp) / "plain"
            plain.mkdir()
            self.assertIsNone(_git_revision(nested))
            self.assertIsNone(_git_revision(plain))

            linked = Path(tmp) / "linked"
            git("worktree", "add", "--detach", str(linked), head)
            self.assertTrue((linked / ".git").is_file())
            self.assertEqual(_git_revision(linked), head)

            broken = Path(tmp) / "broken"
            broken.mkdir()
            (broken / ".git").write_text("gitdir: missing\n", encoding="utf-8")
            with self.assertRaisesRegex(XedFormatError, "cannot verify XED Git revision"):
                _git_revision(broken)

    def test_metadata_errors_do_not_silently_disable_revision_check(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / ".git").mkdir()
            with patch("tools.isa.import_xed.subprocess.run",
                       side_effect=FileNotFoundError("git unavailable")):
                with self.assertRaisesRegex(XedFormatError, "cannot verify XED Git revision"):
                    _git_revision(root)
            for stdout, diagnostic in (
                (f"{root / 'other'}\n{'a' * 40}\n", "root does not match"),
                (f"{root}\nnot-a-sha\n", "invalid XED Git HEAD"),
            ):
                with self.subTest(diagnostic=diagnostic):
                    with patch("tools.isa.import_xed.subprocess.run",
                               return_value=subprocess.CompletedProcess([], 0, stdout=stdout)):
                        with self.assertRaisesRegex(XedFormatError, diagnostic):
                            _git_revision(root)


if __name__ == "__main__":
    unittest.main()
