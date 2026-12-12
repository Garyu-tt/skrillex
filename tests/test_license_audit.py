#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise license inventory author attribution on real Git history."""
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
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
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
            git("mv", "--", "old.txt", "a[1].txt")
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
            report = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env))
            records = {item["path"]: item for item in report["files"]}
            self.assertEqual(set(records), set(expected))
            for path, authors in expected.items():
                with self.subTest(path=path):
                    self.assertEqual(records[path]["git_authors"], authors)
                    self.assertEqual(records[path]["review"], "unverified")
            self.assertEqual(report["revision"], git("rev-parse", "HEAD").decode().strip())


    def test_selected_revision_ignores_later_commits_and_dirty_files(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            def report(*args):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), *args], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "core.autocrlf", "false")
            git("config", "user.name", "Original")
            old = b"# SPDX-License-Identifier: MIT\nCopyright 2020 Original\n"
            new = b"# SPDX-License-Identifier: Apache-2.0\nCopyright 2021 Later\n"
            (root / "a[1].txt").write_bytes(old)
            (root / "removed.txt").write_bytes(b"historical only\n")
            git("add", "--", ".")
            git("commit", "-qm", "initial")
            revision = git("rev-parse", "HEAD").decode().strip()
            git("tag", "fixture-old", revision)
            git("config", "user.name", "Later")
            (root / "a[1].txt").write_bytes(new)
            (root / "removed.txt").unlink()
            (root / "added.txt").write_bytes(b"later only\n")
            git("add", "-A")
            git("commit", "-qm", "later")
            head = git("rev-parse", "HEAD").decode().strip()
            (root / "a[1].txt").write_bytes(b"dirty\x00contents")
            (root / "untracked.txt").write_bytes(b"not in Git\n")
            import hashlib
            for ref in (revision, "fixture-old", "HEAD~1"):
                with self.subTest(ref=ref):
                    data = report("--ref", ref)
                    self.assertEqual(data["revision"], revision)
                    records = {item["path"]: item for item in data["files"]}
                    self.assertEqual(set(records), {"a[1].txt", "removed.txt"})
                    item = records["a[1].txt"]
                    self.assertEqual(item["sha256"], hashlib.sha256(old).hexdigest())
                    self.assertEqual(item["bytes"], len(old))
                    self.assertEqual(item["spdx"], ["MIT"])
                    self.assertEqual(item["notices"], ["Copyright 2020 Original"])
                    self.assertEqual(item["git_authors"], ["Original <fixture@example.invalid>"])
                    self.assertEqual(item["review"], "unverified")
            data = report()
            self.assertEqual(data["revision"], head)
            records = {item["path"]: item for item in data["files"]}
            self.assertEqual(set(records), {"a[1].txt", "added.txt"})
            item = records["a[1].txt"]
            self.assertEqual(item["sha256"], hashlib.sha256(new).hexdigest())
            self.assertEqual(item["spdx"], ["Apache-2.0"])
            self.assertEqual(item["git_authors"], ["Later <fixture@example.invalid>", "Original <fixture@example.invalid>"])
            self.assertEqual((root / "a[1].txt").read_bytes(), b"dirty\x00contents")


if __name__ == "__main__":
    unittest.main()
