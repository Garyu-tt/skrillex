# SPDX-License-Identifier: GPL-2.0-or-later
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools/amd64_license_closure.py"


class ClosureHistoryTests(unittest.TestCase):
    def test_raw_author_identity_and_framing(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            (root / "tools").mkdir()
            (root / "source").mkdir()
            (root / "include").mkdir()
            script = root / "tools/amd64_license_closure.py"
            shutil.copyfile(AUDIT, script)
            (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
            src = root / "source/x64_run.c"
            src.write_text('// SPDX-License-Identifier: MIT\n#include "fixture.h"\n', encoding="utf-8")
            (root / "include/fixture.h").write_text("// fixture\n", encoding="utf-8")
            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("config", "user.name", "\u00c9lodie")
            git("add", "--", "source", "include", "Makefile")
            git("commit", "-qm", "first")
            oldest = git("rev-parse", "HEAD").decode().strip()
            git("config", "user.name", "Second\u2028Author")
            src.write_text(src.read_text(encoding="utf-8") + "// second\n", encoding="utf-8")
            git("add", "--", "source/x64_run.c")
            git("commit", "-qm", "second")

            def inventory():
                report = json.loads(subprocess.check_output([sys.executable, str(script)], cwd=root, env=env))
                return report, next(f for f in report["files"] if f["path"] == "source/x64_run.c")

            expected, record = inventory()
            self.assertEqual(record["authors"], ["Second\u2028Author", "\u00c9lodie"])
            self.assertEqual(record["oldest_visible_commit"], oldest)
            (root / ".mailmap").write_text("Mapped <mapped@example.invalid> <fixture@example.invalid>\n", encoding="utf-8")
            self.assertEqual(git("log", "-1", "--format=%aN"), b"Mapped\n")
            self.assertEqual(inventory()[0], expected)
            git("config", "i18n.logOutputEncoding", "ISO-8859-1")
            self.assertEqual(git("log", "-1", "--format=%an", oldest), b"\xc9lodie\n")
            self.assertEqual(inventory()[0], expected)
            # A local replacement can make HEAD appear to be a new root commit.
            git("replace", "--graft", "HEAD")
            self.assertEqual(len(git("log", "--format=%H", "--", "source/x64_run.c").splitlines()), 1)
            self.assertEqual(inventory()[0], expected)
            # Legacy graft files still alter history with replacement refs disabled.
            git("replace", "-d", "HEAD")
            graft = root / ".git/info/grafts"
            graft.parent.mkdir(parents=True, exist_ok=True)
            graft.write_bytes(git("rev-parse", "HEAD"))
            self.assertEqual(len(git("--no-replace-objects", "log", "--format=%H", "--", "source/x64_run.c").splitlines()), 1)
            self.assertEqual(inventory()[0], expected)
            # An environment-selected graft file must not alter the result either.
            alternate = root / "alternate-grafts"
            graft.rename(alternate)
            env["GIT_GRAFT_FILE"] = str(alternate)
            self.assertEqual(len(git("--no-replace-objects", "log", "--format=%H", "--", "source/x64_run.c").splitlines()), 1)
            self.assertEqual(inventory()[0], expected)


class ShallowClosureTests(unittest.TestCase):
    def test_shallow_history_is_explicit_and_unshallow_recovers_authors(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))
            origin, shallow = root / "origin", root / "shallow"
            origin.mkdir()

            def git(cwd, *args):
                return subprocess.check_output(["git", *args], cwd=cwd, env=env)

            (origin / "source").mkdir()
            (origin / "include").mkdir()
            src = origin / "source/x64_run.c"
            src.write_text('#include "fixture.h"\n', encoding="utf-8")
            (origin / "include/fixture.h").write_text("// header\n", encoding="utf-8")
            (origin / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
            git(origin, "init", "-q")
            git(origin, "config", "user.email", "fixture@example.invalid")
            git(origin, "config", "user.name", "First")
            git(origin, "add", ".")
            git(origin, "commit", "-qm", "first")
            oldest = git(origin, "rev-parse", "HEAD").decode().strip()
            git(origin, "config", "user.name", "Second")
            src.write_text(src.read_text(encoding="utf-8") + "// second\n", encoding="utf-8")
            git(origin, "commit", "-qam", "second")
            head = git(origin, "rev-parse", "HEAD").decode().strip()
            git(root, "clone", "-q", "--depth=1", origin.as_uri(), str(shallow))

            def inventory(repo):
                (repo / "tools").mkdir(exist_ok=True)
                script = repo / "tools/amd64_license_closure.py"
                shutil.copyfile(AUDIT, script)
                return json.loads(subprocess.check_output([sys.executable, str(script)], cwd=repo, env=env))

            full = inventory(origin)
            partial = inventory(shallow)
            self.assertIs(full["history_shallow"], False)
            self.assertIs(partial["history_shallow"], True)
            self.assertIn("shallow", partial["warning"].lower())
            self.assertEqual(full["revision"], head)
            self.assertEqual(partial["revision"], head)
            by_path = lambda report: {record["path"]: record for record in report["files"]}
            self.assertEqual(by_path(full)["source/x64_run.c"]["authors"], ["First", "Second"])
            self.assertEqual(by_path(partial)["source/x64_run.c"]["authors"], ["Second"])
            self.assertEqual(by_path(full)["source/x64_run.c"]["oldest_visible_commit"], oldest)
            self.assertEqual(by_path(partial)["source/x64_run.c"]["oldest_visible_commit"], head)
            git(shallow, "fetch", "-q", "--unshallow")
            self.assertEqual(inventory(shallow), full)



class LiteralClosureTests(unittest.TestCase):
    def test_header_pathspec_is_literal(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)
            for name in ("source", "include", "tools"):
                (root / name).mkdir()
            script = root / "tools/amd64_license_closure.py"
            shutil.copyfile(AUDIT, script)
            (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
            (root / "source/x64_run.c").write_text('#include "fixture[1].h"\n', encoding="utf-8")
            (root / "include/fixture1.h").write_text("// decoy\n", encoding="utf-8")
            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "user.name", "Decoy")
            git("add", "--", "Makefile", "source", "include/fixture1.h")
            git("commit", "-qm", "decoy")
            (root / "include/fixture[1].h").write_text("// real header\n", encoding="utf-8")
            def inventory():
                return subprocess.run([sys.executable, str(script)], cwd=root, env=env, capture_output=True, text=True)
            refused = inventory()
            self.assertNotEqual(refused.returncode, 0)
            self.assertEqual(refused.stdout, "")
            self.assertIn("include/fixture[1].h", refused.stderr)
            git("config", "user.name", "Real")
            git("--literal-pathspecs", "add", "--", "include/fixture[1].h")
            git("commit", "-qm", "real header")
            head = git("rev-parse", "HEAD").decode().strip()
            accepted = inventory()
            self.assertEqual(accepted.returncode, 0, accepted.stderr)
            report = json.loads(accepted.stdout)
            record = next(f for f in report["files"] if f["path"] == "include/fixture[1].h")
            self.assertEqual(record["authors"], ["Real"])
            self.assertEqual(record["oldest_visible_commit"], head)


class RepositorySelectorTests(unittest.TestCase):
    def test_foreign_git_selectors_do_not_rebind_checkout_history(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))
            def git(repo, *args, selected=env):
                return subprocess.check_output(["git", *args], cwd=repo, env=selected)
            for name, author in (("real", "Real"), ("foreign", "Foreign")):
                repo = root / name
                (repo / "source").mkdir(parents=True)
                (repo / "tools").mkdir()
                (repo / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
                (repo / "source/x64_run.c").write_text(f"// {author}\n", encoding="utf-8")
                git(repo, "init", "-q")
                git(repo, "config", "user.name", author)
                git(repo, "config", "user.email", "fixture@example.invalid")
                git(repo, "add", ".")
                git(repo, "commit", "-qm", author)
            real, foreign = root / "real", root / "foreign"
            script = real / "tools/amd64_license_closure.py"
            shutil.copyfile(AUDIT, script)
            def inventory(selected):
                return json.loads(subprocess.check_output([sys.executable, str(script)], cwd=real, env=selected))
            expected = inventory(env)
            self.assertEqual(expected["revision"], git(real, "rev-parse", "HEAD").decode().strip())
            self.assertEqual(expected["files"][0]["authors"], ["Real"])
            selected = {**env, "GIT_DIR": str(foreign / ".git"), "GIT_WORK_TREE": str(foreign)}
            self.assertEqual(git(real, "rev-parse", "HEAD", selected=selected), git(foreign, "rev-parse", "HEAD"))
            self.assertEqual(inventory(selected), expected)
            git(foreign, "rm", "--cached", "source/x64_run.c")
            foreign_index = {**env, "GIT_INDEX_FILE": str(foreign / ".git/index")}
            self.assertEqual(git(real, "ls-files", "--", "source/x64_run.c", selected=foreign_index), b"")
            self.assertEqual(inventory(foreign_index), expected)



class SymlinkClosureTests(unittest.TestCase):
    def test_symlink_dependency_does_not_borrow_path_history(self):
        for mode in ("source", "header", "parent"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as directory:
                top = Path(directory)
                root, foreign = top / "repo", top / "foreign"
                for folder in (root / "source", root / "include", root / "tools", foreign):
                    folder.mkdir(parents=True)
                env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
                env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(top / "no-config"))
                def git(*args):
                    return subprocess.check_output(["git", *args], cwd=root, env=env)
                script = root / "tools/amd64_license_closure.py"
                shutil.copyfile(AUDIT, script)
                (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
                src, hdr = root / "source/x64_run.c", root / "include/fixture.h"
                src.write_text('#include "fixture.h"\n', encoding="utf-8")
                hdr.write_text("// committed header\n", encoding="utf-8")
                git("init", "-q")
                git("config", "user.name", "Fixture")
                git("config", "user.email", "fixture@example.invalid")
                git("add", "--", "source", "include", "Makefile")
                git("commit", "-qm", "regular files")
                def inventory():
                    return subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                          capture_output=True, text=True)
                accepted = inventory()
                self.assertEqual(accepted.returncode, 0, accepted.stderr)
                self.assertEqual(len(json.loads(accepted.stdout)["files"]), 2)
                if mode == "source":
                    target = foreign / src.name
                    target.write_text(src.read_text(encoding="utf-8"), encoding="utf-8")
                    src.unlink()
                    src.symlink_to(target)
                    git("add", "--", "source/x64_run.c")
                    git("commit", "-qm", "tracked source symlink")
                    refused_path = "source/x64_run.c"
                elif mode == "header":
                    target = root / "alternate.h"
                    target.write_text("// unrelated local bytes\n", encoding="utf-8")
                    hdr.unlink()
                    hdr.symlink_to(target)
                    refused_path = "include/fixture.h"
                else:
                    (foreign / hdr.name).write_text("// foreign header\n", encoding="utf-8")
                    hdr.unlink()
                    hdr.parent.rmdir()
                    hdr.parent.symlink_to(foreign, target_is_directory=True)
                    refused_path = "include/fixture.h"
                refused = inventory()
                self.assertNotEqual(refused.returncode, 0)
                self.assertEqual(refused.stdout, "")
                self.assertIn("symbolic link dependency " + refused_path, refused.stderr)


if __name__ == "__main__":
    unittest.main()
