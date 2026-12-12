#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify that the license inventory reads the selected Git snapshot, not the worktree."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class LicenseAuditSnapshot(unittest.TestCase):
    def test_selected_commit_is_authoritative(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            def audit(ref):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Original")
            old = b"# SPDX-License-Identifier: GPL-2.0-only\n# Copyright 2020 Original\n"
            new = b"# SPDX-License-Identifier: MIT\n# Copyright 2021 Later\n"
            binary = b"SPDX-License-Identifier: MIT\x00Copyright 2020 Fake\n"
            (root / "source.txt").write_bytes(old)
            (root / "binary.dat").write_bytes(binary)
            git("add", "--", ".")
            git("commit", "-qm", "original")
            first = git("rev-parse", "HEAD").decode().strip()
            git("tag", "snapshot", first)
            git("config", "user.name", "Later")
            (root / "source.txt").write_bytes(new)
            (root / "binary.dat").unlink()
            (root / "new.txt").write_bytes(b"new tracked file\n")
            git("add", "-A")
            git("commit", "-qm", "later")
            head = git("rev-parse", "HEAD").decode().strip()
            (root / "source.txt").write_bytes(b"dirty content\n")
            (root / "untracked.txt").write_bytes(b"untracked\n")
            status = git("status", "--porcelain=v1", "-z")
            for ref, revision, expected, contents, authors in (
                ("snapshot", first, {"source.txt", "binary.dat"}, old, ["Original"]),
                (first, first, {"source.txt", "binary.dat"}, old, ["Original"]),
                ("HEAD", head, {"source.txt", "new.txt"}, new, ["Later", "Original"]),
            ):
                with self.subTest(ref=ref):
                    report = audit(ref)
                    self.assertEqual(report["revision"], revision)
                    self.assertIn("do not establish copyright ownership", report["warning"])
                    records = {item["path"]: item for item in report["files"]}
                    self.assertEqual(set(records), expected)
                    source = records["source.txt"]
                    self.assertEqual(source["sha256"], hashlib.sha256(contents).hexdigest())
                    self.assertEqual(source["bytes"], len(contents))
                    self.assertEqual(source["object"], git("rev-parse", revision + ":source.txt").decode().strip())
                    self.assertEqual(source["spdx"], ["GPL-2.0-only" if revision == first else "MIT"])
                    self.assertEqual(source["git_authors"], [a + " <fixture@example.invalid>" for a in authors])
                    self.assertTrue(all(x["review"] == "unverified" for x in records.values()))
                    if revision == first:
                        blob = records["binary.dat"]
                        self.assertTrue(blob["binary"])
                        self.assertEqual(blob["sha256"], hashlib.sha256(binary).hexdigest())
                        self.assertEqual(blob["bytes"], len(binary))
                        self.assertNotIn("spdx", blob)
                        self.assertNotIn("notices", blob)
            self.assertEqual(git("status", "--porcelain=v1", "-z"), status)
            self.assertEqual((root / "source.txt").read_bytes(), b"dirty content\n")


if __name__ == "__main__":
    unittest.main()
