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


    def test_shallow_history_is_rejected_until_unshallowed(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "source"
            source.mkdir()
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(source / "no-config"))

            def git(cwd, *args):
                return subprocess.check_output(["git", *args], cwd=cwd, env=env)

            def inventory(cwd):
                return subprocess.run([sys.executable, str(AUDIT)], cwd=cwd, env=env,
                                      capture_output=True, check=False)

            git(source, "init", "-q")
            git(source, "config", "user.email", "fixture@example.invalid")
            git(source, "config", "commit.gpgsign", "false")
            git(source, "config", "user.name", "Original")
            path = source / "source.txt"
            path.write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git(source, "add", "--", "source.txt")
            git(source, "commit", "-qm", "initial")
            git(source, "config", "user.name", "Editor")
            path.write_text("SPDX-License-Identifier: MIT\nsecond line\n", encoding="utf-8")
            git(source, "commit", "-qam", "edit")
            complete = inventory(source)
            self.assertEqual(complete.returncode, 0, complete.stderr)
            expected = json.loads(complete.stdout)
            self.assertEqual(expected["files"][0]["git_authors"],
                             ["Editor <fixture@example.invalid>", "Original <fixture@example.invalid>"])
            for depth in (1, 2):
                with self.subTest(depth=depth):
                    clone = Path(directory) / f"clone-{depth}"
                    git(source, "clone", "-q", "--no-local", "--depth", str(depth), ".", str(clone))
                    shallow = git(clone, "rev-parse", "--is-shallow-repository").strip()
                    if shallow == b"true":
                        refused = inventory(clone)
                        self.assertNotEqual(refused.returncode, 0)
                        self.assertEqual(refused.stdout, b"")
                        self.assertIn(b"shallow", refused.stderr)
                        self.assertEqual(git(clone, "rev-parse", "--is-shallow-repository").strip(), b"true")
                        git(clone, "fetch", "-q", "--unshallow")
                    else:
                        # Git may omit the shallow boundary when depth reaches the root.
                        self.assertEqual(depth, 2)
                    self.assertEqual(git(clone, "rev-parse", "--is-shallow-repository").strip(), b"false")
                    recovered = inventory(clone)
                    self.assertEqual(recovered.returncode, 0, recovered.stderr)
                    self.assertEqual(json.loads(recovered.stdout), expected)


if __name__ == "__main__":
    unittest.main()
