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


    def test_historical_authors_do_not_depend_on_mailmap(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "working"
            root.mkdir()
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
            (root / "source.txt").write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            original = git("rev-parse", "HEAD")
            expected = inventory(original)
            self.assertEqual(expected["files"][0]["git_authors"],
                             ["Original <fixture@example.invalid>"])
            alias = "Alias <alias@example.invalid> <fixture@example.invalid>\n"
            mailmap = root / ".mailmap"
            external = Path(directory) / "external-mailmap"
            for source in (mailmap, external):
                with self.subTest(source=source.name):
                    source.write_text(alias, encoding="utf-8")
                    if source == external:
                        git("config", "mailmap.file", str(source))
                    try:
                        self.assertEqual(git("log", "-1", "--format=%aN <%aE>", original),
                                         "Alias <alias@example.invalid>")
                        self.assertEqual(inventory(original), expected)
                    finally:
                        if source == external:
                            git("config", "--unset", "mailmap.file")
                        source.unlink()
            self.assertEqual(inventory(original), expected)


    def test_author_encoding_is_independent_of_git_log_config(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            def inventory(ref):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "\u00c9lodie")
            (root / "source.txt").write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            original = git("rev-parse", "HEAD").decode().strip()
            expected = inventory(original)
            self.assertEqual(expected["files"][0]["git_authors"],
                             ["\u00c9lodie <fixture@example.invalid>"])
            for encoding, codec in (("ISO-8859-1", "latin-1"), ("UTF-8", "utf-8")):
                with self.subTest(encoding=encoding):
                    git("config", "i18n.logOutputEncoding", encoding)
                    try:
                        # Positive control: Git really honors this output setting.
                        self.assertEqual(git("log", "-1", "--format=%an <%ae>", original),
                                         "\u00c9lodie <fixture@example.invalid>\n".encode(codec))
                        self.assertEqual(inventory(original), expected)
                    finally:
                        git("config", "--unset", "i18n.logOutputEncoding")
            self.assertEqual(inventory(original), expected)

    def test_author_boundaries_and_encoding_together(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            names = ["\u00c9lodie\u2028Research", "Second\u0085Author", "Ordinary"]
            for index, name in enumerate(names):
                git("config", "user.name", name)
                (root / "source.txt").write_text(f"revision {index}\n", encoding="utf-8")
                git("add", "--", "source.txt")
                git("commit", "-qm", f"revision {index}")
            ref = git("rev-parse", "HEAD").decode().strip()
            expected = sorted(f"{name} <fixture@example.invalid>" for name in names)
            for encoding in ("UTF-8", "ISO-8859-1"):
                with self.subTest(encoding=encoding):
                    git("config", "i18n.logOutputEncoding", encoding)
                    report = json.loads(subprocess.check_output(
                        [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))
                    self.assertEqual(report["files"][0]["git_authors"], expected)
                    self.assertEqual(report["revision"], ref)

    def test_root_author_is_not_hidden_by_git_log_config(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Initial")
            (root / "source.txt").write_text("first\n", encoding="utf-8")
            (root / "root-only.txt").write_text("root\n", encoding="utf-8")
            git("add", "--", ".")
            git("commit", "-qm", "root")
            git("config", "user.name", "Second")
            (root / "source.txt").write_text("second\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "second")
            ref = git("rev-parse", "HEAD").decode().strip()
            expected = {"root-only.txt": ["Initial <fixture@example.invalid>"],
                        "source.txt": ["Initial <fixture@example.invalid>", "Second <fixture@example.invalid>"]}
            for setting in ("true", "false"):
                with self.subTest(setting=setting):
                    git("config", "log.showRoot", setting)
                    raw = git("log", "--follow", "-z", "--format=%an", ref, "--", "source.txt")
                    self.assertEqual(raw, b"Second\0Initial\0" if setting == "true" else b"Second\0")
                    report = json.loads(subprocess.check_output(
                        [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))
                    self.assertEqual({item["path"]: item["git_authors"] for item in report["files"]}, expected)
                    self.assertEqual(report["revision"], ref)
                    self.assertEqual(git("config", "log.showRoot").decode().strip(), setting)


if __name__ == "__main__":
    unittest.main()
