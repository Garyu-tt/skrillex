#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise license inventory author attribution on real Git history."""
import base64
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
                    self.assertNotIn("path_bytes_base64", records[path])
            self.assertEqual(report["revision"], git("rev-parse", "HEAD").decode().strip())

    @unittest.skipIf(os.name == "nt", "Git for Windows does not support arbitrary byte pathnames")
    def test_non_utf8_git_path_has_reversible_json_encoding(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "user.name", "Byte Path")
            raw_path = b"invalid-\xff-name.txt"
            fd = os.open(os.fsencode(root) + b"/" + raw_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "wb") as target:
                target.write(b"SPDX-License-Identifier: MIT\n")
            git("add", "-A", "--", ".")
            git("commit", "-qm", "add non-UTF-8 pathname")

            encoded = subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env)
            report = json.loads(encoded)
            record = report["files"][0]
            self.assertEqual(base64.b64decode(record["path_bytes_base64"], validate=True), raw_path)
            self.assertEqual(os.fsencode(record["path"]), raw_path)
            self.assertEqual(record["git_authors"], ["Byte Path <fixture@example.invalid>"])

    @unittest.skipIf(os.name == "nt", "Git for Windows does not support arbitrary byte pathnames")
    def test_non_utf8_directory_component_round_trips_as_full_relative_path(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "nested@example.invalid")
            git("config", "user.name", "Nested Byte Path")
            raw_dir = b"dir-\xfe"
            os.mkdir(os.fsencode(root) + b"/" + raw_dir)
            raw_path = raw_dir + b"/file.txt"
            fd = os.open(os.fsencode(root) + b"/" + raw_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "wb") as target:
                target.write(b"SPDX-License-Identifier: MIT\n")
            git("add", "-A", "--", ".")
            git("commit", "-qm", "add nested non-UTF-8 pathname")

            report = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env))
            self.assertEqual(len(report["files"]), 1)
            record = report["files"][0]
            self.assertEqual(base64.b64decode(record["path_bytes_base64"], validate=True), raw_path)
            self.assertEqual(os.fsencode(record["path"]), raw_path)
            self.assertEqual(record["git_authors"], ["Nested Byte Path <nested@example.invalid>"])


if __name__ == "__main__":
    unittest.main()
