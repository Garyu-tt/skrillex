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
            report = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env))
            records = {item["path"]: item for item in report["files"]}
            self.assertEqual(set(records), set(expected))
            for path, authors in expected.items():
                with self.subTest(path=path):
                    self.assertEqual(records[path]["git_authors"], authors)
                    self.assertEqual(records[path]["review"], "unverified")
            self.assertEqual(report["revision"], git("rev-parse", "HEAD").decode().strip())


    def test_annotated_tag_pins_bytes_paths_and_author_history(self):
        import hashlib
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "tag.gpgsign", "false")
            git("config", "user.name", "Original")
            old = b"# SPDX-License-Identifier: MIT\noriginal\n"
            new = b"# SPDX-License-Identifier: BSD-2-Clause\nchanged\n"
            file = root / "source.txt"
            file.write_bytes(old)
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            revision = git("rev-parse", "HEAD").decode().strip()
            blob = git("rev-parse", "HEAD:source.txt").decode().strip()
            git("tag", "-a", "release-fixture", "-m", "release")
            git("config", "user.name", "Later")
            file.write_bytes(new)
            (root / "later.txt").write_bytes(b"later\n")
            git("add", "--", ".")
            git("commit", "-qm", "later")
            file.write_bytes(b"uncommitted\n")
            for ref in (revision, "release-fixture"):
                with self.subTest(ref=ref):
                    report = json.loads(subprocess.check_output(
                        [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))
                    self.assertEqual(report["revision"], revision)
                    self.assertEqual(len(report["files"]), 1)
                    item = report["files"][0]
                    self.assertEqual(item["path"], "source.txt")
                    self.assertEqual(item["object"], blob)
                    self.assertEqual(item["sha256"], hashlib.sha256(old).hexdigest())
                    self.assertEqual(item["bytes"], len(old))
                    self.assertEqual(item["spdx"], ["MIT"])
                    self.assertEqual(item["git_authors"], ["Original <fixture@example.invalid>"])
                    self.assertEqual(item["review"], "unverified")
            head = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env))
            records = {item["path"]: item for item in head["files"]}
            self.assertEqual(set(records), {"source.txt", "later.txt"})
            self.assertEqual(records["source.txt"]["sha256"], hashlib.sha256(new).hexdigest())
            self.assertEqual(records["source.txt"]["git_authors"],
                             ["Later <fixture@example.invalid>", "Original <fixture@example.invalid>"])


if __name__ == "__main__":
    unittest.main()
