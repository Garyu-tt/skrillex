#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise license inventory author attribution on real Git history."""
from itertools import product
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class LicenseAudit(unittest.TestCase):
    def test_tracked_paths_are_literal_and_follow_renames(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.upper().startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Original")
            (root / "old.txt").write_text("literal file\n", encoding="utf-8")
            (root / "a1.txt").write_text("decoy\n", encoding="utf-8")
            git("add", "--", ".")
            git("commit", "-qm", "initial")
            git("config", "user.name", "Renamer")
            # Git for Windows treats brackets as pathspec metacharacters even
            # after ``--`` in ``git mv``.  Rename through the filesystem, then
            # stage the complete tree so this fixture exercises the audit
            # behavior instead of depending on command-specific glob rules.
            (root / "old.txt").rename(root / "a[1].txt")
            git("add", "-A", "--", ".")
            git("commit", "-qm", "rename")
            git("config", "user.name", "Decoy")
            (root / "a1.txt").write_text("different decoy\n", encoding="utf-8")
            git("add", "--", "a1.txt")
            git("commit", "-qm", "decoy change")
            expected = {
                "a[1].txt": ["Original <fixture@example.invalid>", "Renamer <fixture@example.invalid>"],
                "a1.txt": ["Decoy <fixture@example.invalid>", "Original <fixture@example.invalid>"],
            }
            if os.name != "nt":
                git("config", "user.name", "Colon")
                (root / ":literal.txt").write_text("colon\n", encoding="utf-8")
                git("add", "--", "./:literal.txt")
                git("commit", "-qm", "colon name")
                expected[":literal.txt"] = ["Colon <fixture@example.invalid>"]
            # Caller pathspec defaults must not override literal per-file attribution.
            settings = ("GIT_LITERAL_PATHSPECS", "GIT_GLOB_PATHSPECS",
                        "GIT_NOGLOB_PATHSPECS", "GIT_ICASE_PATHSPECS")
            for values in product((None, "1"), repeat=len(settings)):
                with self.subTest(values=values):
                    audit_env = dict(env)
                    audit_env.update((key, value) for key, value in zip(settings, values)
                                     if value is not None)
                    report = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=audit_env))
                    records = {item["path"]: item for item in report["files"]}
                    self.assertEqual(set(records), set(expected))
                    for path, authors in expected.items():
                        with self.subTest(path=path):
                            self.assertEqual(records[path]["git_authors"], authors)
                            self.assertEqual(records[path]["review"], "unverified")
                    self.assertEqual(report["revision"], git("rev-parse", "HEAD").decode().strip())


if __name__ == "__main__":
    unittest.main()
