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


    def test_unicode_author_record_boundaries(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            path = root / "source.txt"
            expected = []
            for index, separator in enumerate(("\u0085", "\u2028", "\u2029", "-")):
                author = "Left" + separator + "Right"
                git("config", "user.name", author)
                path.write_text(f"revision {index}\n", encoding="utf-8")
                git("add", "--", "source.txt")
                git("commit", "-qm", f"revision {index}")
                expected.append(author + " <fixture@example.invalid>")
            # The separators are real bytes in Git's UTF-8 output, not escapes.
            raw = git("log", "--encoding=UTF-8", "--format=%an <%ae>", "--", "source.txt")
            self.assertEqual(raw.decode("utf-8").split("\n")[:-1], expected[::-1])
            report = json.loads(subprocess.check_output(
                [sys.executable, str(AUDIT)], cwd=root, env=env))
            self.assertEqual(report["files"][0]["git_authors"], sorted(expected))
            self.assertNotIn("", report["files"][0]["git_authors"])


    @unittest.skipUnless(os.name == "posix", "uses a synthetic POSIX signature helper")
    def test_historical_authors_exclude_signature_diagnostics(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "working"
            root.mkdir()
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args, input=None):
                return subprocess.check_output(["git", *args], cwd=root, env=env, input=input)

            def inventory(ref):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", ref], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "user.name", "Original")
            git("config", "commit.gpgsign", "false")
            (root / "source.txt").write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            headers, message = git("cat-file", "commit", "HEAD").split(b"\n\n", 1)
            # This is a synthetic commit object, not a valid or trusted signature.
            signed = headers + (b"\ngpgsig -----BEGIN PGP SIGNATURE-----\n"
                                b" fake\n -----END PGP SIGNATURE-----\n\n") + message
            ref = git("hash-object", "-t", "commit", "-w", "--stdin", input=signed).decode().strip()
            helper = Path(directory) / "fixture-gpg"
            marker = Path(directory) / "invoked"
            helper.write_text('#!/bin/sh\nprintf invoked > "$(dirname "$0")/invoked"\n'
                              'printf "fixture-signature-diagnostic\\n" >&2\nexit 1\n', encoding="utf-8")
            helper.chmod(0o700)
            git("config", "gpg.program", str(helper))
            git("config", "log.showSignature", "false")
            expected = inventory(ref)
            self.assertEqual(expected["files"][0]["git_authors"],
                             ["Original <fixture@example.invalid>"])
            self.assertFalse(marker.exists())
            git("config", "log.showSignature", "true")
            self.assertIn(b"fixture-signature-diagnostic", git("log", "-1", "--format=%an <%ae>", ref))
            self.assertTrue(marker.exists())
            marker.unlink()
            actual = inventory(ref)
            self.assertEqual(actual, expected)
            self.assertFalse(marker.exists(), "author inventory must not invoke signature verification")


    def test_root_author_is_independent_of_git_log_config(self):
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
            git("config", "user.name", "Original")
            path = root / "source.txt"
            path.write_text("original\n", encoding="utf-8")
            git("add", "--", "source.txt")
            git("commit", "-qm", "original")
            original = git("rev-parse", "HEAD").decode().strip()
            git("config", "user.name", "Editor")
            path.write_text("updated\n", encoding="utf-8")
            git("commit", "-qam", "edit")
            expected = {ref: inventory(ref) for ref in (original, "HEAD")}
            self.assertEqual(expected[original]["files"][0]["git_authors"],
                             ["Original <fixture@example.invalid>"])
            self.assertEqual(expected["HEAD"]["files"][0]["git_authors"],
                             ["Editor <fixture@example.invalid>", "Original <fixture@example.invalid>"])
            git("config", "log.showRoot", "false")
            self.assertEqual(git("log", "--follow", "--format=%an", "HEAD", "--", "source.txt"), b"Editor\n")
            for ref in (original, "HEAD"):
                with self.subTest(ref=ref):
                    self.assertEqual(inventory(ref), expected[ref])


    def test_combined_log_configuration_preserves_renamed_history(self):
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
            (root / "original.txt").write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git("add", "--", "original.txt")
            git("commit", "-qm", "initial")
            initial = git("rev-parse", "HEAD").decode().strip()
            git("config", "user.name", "Left\u0085Right")
            git("mv", "--", "original.txt", "renamed.txt")
            git("commit", "-qm", "rename")
            expected = {ref: inventory(ref) for ref in (initial, "HEAD")}
            self.assertEqual(expected[initial]["files"][0]["git_authors"],
                             ["\u00c9lodie <fixture@example.invalid>"])
            self.assertEqual(expected["HEAD"]["files"][0]["git_authors"],
                             ["Left\u0085Right <fixture@example.invalid>", "\u00c9lodie <fixture@example.invalid>"])
            git("config", "log.showRoot", "false")
            git("config", "i18n.logOutputEncoding", "ISO-8859-1")
            self.assertEqual(git("log", "--follow", "--format=%an", "HEAD", "--", "renamed.txt"),
                             b"Left\x85Right\n")
            for ref in (initial, "HEAD"):
                with self.subTest(ref=ref):
                    self.assertEqual(inventory(ref), expected[ref])


    def test_shallow_history_cannot_masquerade_as_complete_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "original"
            root.mkdir()
            shallow = Path(directory) / "shallow"
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(cwd, *args):
                return subprocess.check_output(["git", *args], cwd=cwd, env=env).decode().strip()

            def inventory(cwd):
                return subprocess.run([sys.executable, str(AUDIT)], cwd=cwd, env=env,
                                      capture_output=True)

            git(root, "init", "-q")
            git(root, "config", "user.email", "fixture@example.invalid")
            git(root, "config", "commit.gpgsign", "false")
            git(root, "config", "user.name", "Original")
            (root / "source.txt").write_text("SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git(root, "add", "--", "source.txt")
            git(root, "commit", "-qm", "original")
            git(root, "config", "user.name", "Editor")
            (root / "source.txt").write_text("SPDX-License-Identifier: MIT\nedit\n", encoding="utf-8")
            git(root, "commit", "-qam", "edit")
            full = inventory(root)
            self.assertEqual(full.returncode, 0, full.stderr)
            expected = json.loads(full.stdout)
            self.assertEqual(expected["files"][0]["git_authors"],
                             ["Editor <fixture@example.invalid>", "Original <fixture@example.invalid>"])
            git(root, "clone", "-q", "--depth=1", root.as_uri(), str(shallow))
            self.assertEqual(git(shallow, "rev-parse", "--is-shallow-repository"), "true")
            self.assertEqual(git(shallow, "rev-parse", "HEAD"), expected["revision"])
            refused = inventory(shallow)
            self.assertEqual(refused.returncode, 2, refused.stderr)
            self.assertEqual(refused.stdout, b"")
            self.assertIn(b"shallow repository", refused.stderr)
            git(shallow, "fetch", "-q", "--unshallow")
            restored = inventory(shallow)
            self.assertEqual(restored.returncode, 0, restored.stderr)
            self.assertEqual(json.loads(restored.stdout), expected)

    def test_legacy_grafts_do_not_change_inventory_or_ref_ancestry(self):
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
            for author in ("Original", "Editor"):
                git("config", "user.name", author)
                (root / "source.txt").write_text(author + "\n", encoding="utf-8")
                git("add", "--", "source.txt")
                git("commit", "-qm", author)
            expected = {ref: inventory(ref) for ref in ("HEAD", "HEAD^")}
            self.assertEqual(expected["HEAD"]["files"][0]["git_authors"],
                             ["Editor <fixture@example.invalid>", "Original <fixture@example.invalid>"])
            graft = root / ".git" / "info" / "grafts"
            graft.parent.mkdir(parents=True, exist_ok=True)
            graft.write_bytes(git("rev-parse", "HEAD"))
            alternate = root / "alternate grafts"
            for kind in ("default", "alternate"):
                if kind == "alternate":
                    graft.rename(alternate)
                    env["GIT_GRAFT_FILE"] = str(alternate)
                with self.subTest(kind=kind):
                    self.assertEqual(git("--no-replace-objects", "log", "--format=%an",
                                         "--", "source.txt"), b"Editor\n")
                    for ref in ("HEAD", "HEAD^"):
                        self.assertEqual(inventory(ref), expected[ref])
            env.pop("GIT_GRAFT_FILE")
            alternate.unlink()
            self.assertEqual(inventory("HEAD"), expected["HEAD"])


    def test_modified_renames_ignore_local_and_inline_limits(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            def inventory():
                return json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "Original")
            for n in range(5):
                (root / f"old{n}.txt").write_text("".join(f"{n} line {i}\n" for i in range(100)), encoding="utf-8")
            git("add", "--", ".")
            git("commit", "-qm", "original")
            git("config", "user.name", "Renamer")
            for n in range(5):
                git("mv", "--", f"old{n}.txt", f"new{n}.txt")
                with (root / f"new{n}.txt").open("a", encoding="utf-8") as handle:
                    handle.write("new line\n")
            git("add", "--", ".")
            git("commit", "-qm", "modified renames")
            git("config", "diff.renameLimit", "0")
            expected = inventory()
            self.assertEqual(len(expected["files"]), 5)
            for record in expected["files"]:
                self.assertEqual(record["git_authors"], ["Original <fixture@example.invalid>", "Renamer <fixture@example.invalid>"])
            for limit in ("1", "2"):
                with self.subTest(local=limit):
                    git("config", "diff.renameLimit", limit)
                    self.assertEqual(inventory(), expected)
                    self.assertEqual(git("config", "diff.renameLimit").strip(), limit.encode())
            git("config", "diff.renameLimit", "0")
            env.update(GIT_CONFIG_COUNT="1", GIT_CONFIG_KEY_0="diff.renameLimit", GIT_CONFIG_VALUE_0="1")
            self.assertEqual(inventory(), expected)


if __name__ == "__main__":
    unittest.main()
