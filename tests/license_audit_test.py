# SPDX-License-Identifier: GPL-2.0-or-later
"""Synthetic Git history: inventory paths are literal, not pathspec patterns."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class LicenseAuditTest(unittest.TestCase):
    def test_literal_history_and_rename(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
            def git(*args, author="Original"):
                identity = dict(env, GIT_AUTHOR_NAME=author, GIT_COMMITTER_NAME=author,
                                GIT_AUTHOR_EMAIL=author.lower() + "@example.invalid",
                                GIT_COMMITTER_EMAIL=author.lower() + "@example.invalid")
                return subprocess.check_output(["git", *args], cwd=root, env=identity, text=True).strip()
            git("init", "-q")
            (root / "old.c").write_text("original\n", encoding="utf-8")
            git("add", "--", "old.c")
            git("commit", "-qm", "original")
            git("--literal-pathspecs", "mv", "old.c", "a[1].c")
            git("commit", "-qm", "rename", author="Rename")
            (root / "a1.c").write_text("unrelated\n", encoding="utf-8")
            git("add", "--", "a1.c")
            git("commit", "-qm", "unrelated", author="Other")
            report = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env))
            records = {r["path"]: r for r in report["files"]}
            self.assertEqual(records["a[1].c"]["git_authors"],
                             ["Original <original@example.invalid>", "Rename <rename@example.invalid>"])
            self.assertEqual(records["a1.c"]["git_authors"], ["Other <other@example.invalid>"])
            self.assertTrue(all(r["review"] == "unverified" for r in records.values()))


if __name__ == "__main__":
    unittest.main()
