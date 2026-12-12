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


    def test_inventory_is_repository_relative_from_nested_and_bare_directories(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "working"
            root.mkdir()
            nested = root / "sub" / "deep"
            nested.mkdir(parents=True)
            bare = Path(directory) / "bare.git"
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            def inventory(cwd, ref):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", ref], cwd=cwd, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Original")
            (root / "top.txt").write_text("root\n", encoding="utf-8")
            (nested / "old.txt").write_text("nested\n", encoding="utf-8")
            git("add", "--", ".")
            git("commit", "-qm", "initial")
            initial = git("rev-parse", "HEAD").decode().strip()
            git("config", "user.name", "Renamer")
            git("mv", "--", "sub/deep/old.txt", "sub/deep/a[1].txt")
            git("commit", "-qm", "rename")
            git("clone", "-q", "--bare", ".", str(bare))
            (root / "top.txt").write_text("uncommitted\n", encoding="utf-8")
            for ref, paths in [(initial, {"top.txt", "sub/deep/old.txt"}),
                               ("HEAD", {"top.txt", "sub/deep/a[1].txt"})]:
                expected = inventory(root, ref)
                records = {item["path"]: item for item in expected["files"]}
                self.assertEqual(set(records), paths)
                self.assertEqual(records["top.txt"]["git_authors"],
                                 ["Original <fixture@example.invalid>"])
                nested_path = next(path for path in paths if path.startswith("sub/"))
                authors = ["Original <fixture@example.invalid>"]
                if ref == "HEAD":
                    authors.append("Renamer <fixture@example.invalid>")
                self.assertEqual(records[nested_path]["git_authors"], authors)
                for cwd in (root / "sub", nested, bare):
                    with self.subTest(ref=ref, cwd=cwd.name):
                        self.assertEqual(inventory(cwd, ref), expected)


    def test_inventory_ignores_git_replace_refs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env).decode().strip()

            def inventory(ref):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Original")
            path = root / "source.txt"
            path.write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            original = git("rev-parse", "HEAD")
            original_blob = git("rev-parse", "HEAD:source.txt")
            expected = inventory(original)
            git("config", "user.name", "Replacement")
            path.write_text("SPDX-License-Identifier: GPL-2.0-only\n", encoding="utf-8")
            git("commit", "-qam", "replacement")
            replacement = git("rev-parse", "HEAD")
            replacement_blob = git("rev-parse", "HEAD:source.txt")
            for old, new in ((original_blob, replacement_blob), (original, replacement)):
                with self.subTest(object=old):
                    git("replace", old, new)
                    try:
                        self.assertEqual(git("cat-file", "-p", old), git("cat-file", "-p", new))
                        self.assertEqual(inventory(original), expected)
                    finally:
                        git("replace", "-d", old)
            self.assertNotEqual(inventory(replacement), expected)
            self.assertEqual(inventory(original), expected)


    def test_shallow_history_refused_until_unshallowed(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "origin"
            root.mkdir()
            clone = Path(directory) / "shallow"
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args, cwd=root):
                return subprocess.check_output(["git", *args], cwd=cwd, env=env).decode().strip()

            def inventory(cwd):
                return subprocess.run([sys.executable, str(AUDIT)], cwd=cwd, env=env,
                                      capture_output=True, text=True, check=False)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Original")
            (root / "source.txt").write_text("first\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            git("config", "user.name", "Second")
            (root / "source.txt").write_text("second\n", encoding="utf-8")
            git("commit", "-qam", "second")
            expected = inventory(root)
            self.assertEqual(expected.returncode, 0, expected.stderr)
            report = json.loads(expected.stdout)
            self.assertEqual(report["files"][0]["git_authors"],
                             ["Original <fixture@example.invalid>", "Second <fixture@example.invalid>"])
            git("clone", "-q", "--depth=1", root.resolve().as_uri(), str(clone))
            self.assertEqual(git("rev-parse", "--is-shallow-repository", cwd=clone), "true")
            self.assertEqual(git("rev-parse", "HEAD", cwd=clone), report["revision"])
            refused = inventory(clone)
            self.assertEqual(refused.returncode, 2, refused.stderr)
            self.assertEqual(refused.stdout, "")
            self.assertIn("shallow repository", refused.stderr)
            self.assertNotIn("Traceback", refused.stderr)
            self.assertEqual(git("rev-parse", "--is-shallow-repository", cwd=clone), "true")
            git("fetch", "-q", "--unshallow", cwd=clone)
            recovered = inventory(clone)
            self.assertEqual(recovered.returncode, 0, recovered.stderr)
            self.assertEqual(json.loads(recovered.stdout), report)


if __name__ == "__main__":
    unittest.main()
