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


    @unittest.skipUnless(os.name == "posix", "requires a POSIX verifier fixture")
    def test_inventory_does_not_invoke_signature_verifier(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args, input=None):
                return subprocess.check_output(["git", *args], cwd=root, env=env, input=input)

            def inventory():
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT)], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.name", "Original")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            (root / "source.txt").write_text("synthetic\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "initial")
            # A synthetic signature header is sufficient; no key or real signature is needed.
            commit = git("cat-file", "commit", "HEAD").replace(
                b"\n\n", b"\ngpgsig -----BEGIN PGP SIGNATURE-----\n synthetic\n -----END PGP SIGNATURE-----\n\n", 1)
            signed = git("hash-object", "-t", "commit", "-w", "--stdin", input=commit).decode().strip()
            git("update-ref", "HEAD", signed)
            marker = root / "called"
            verifier = root / "verifier"
            verifier.write_text("#!/bin/sh\n: > called\n", encoding="utf-8")
            verifier.chmod(0o700)
            git("config", "gpg.program", str(verifier))
            git("config", "log.showSignature", "true")
            # Positive control: the Git setting really invokes the fixture verifier.
            git("log", "-1", "--format=%aN <%aE>")
            self.assertTrue(marker.exists())
            marker.unlink()
            report = inventory()
            self.assertFalse(marker.exists())
            self.assertEqual(report["revision"], signed)
            self.assertEqual(report["files"][0]["git_authors"], ["Original <fixture@example.invalid>"])
            self.assertEqual(git("config", "--get", "log.showSignature").strip(), b"true")
            git("config", "log.showSignature", "false")
            self.assertEqual(inventory(), report)
            self.assertFalse(marker.exists())


if __name__ == "__main__":
    unittest.main()
