# SPDX-License-Identifier: GPL-2.0-or-later
import hashlib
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
            # Local log.showRoot must not erase the initial author or header history.
            git("config", "log.showRoot", "false")
            self.assertEqual(len(git("log", "--follow", "--format=%H", "--", "source/x64_run.c").splitlines()), 1)
            self.assertEqual(inventory()[0], expected)
            git("config", "--unset", "log.showRoot")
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


class RevisionBytesTests(unittest.TestCase):
    def test_inventory_discloses_bytes_not_in_recorded_revision(self):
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
            src = root / "source/x64_run.c"
            header = root / "include/fixture.h"
            original = b'#include "fixture.h"\n'
            src.write_bytes(original)
            header.write_bytes(b"// header\n")
            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "user.name", "First")
            git("add", "--", "source", "include", "Makefile")
            git("commit", "-qm", "first")
            def inventory(expected_src, expected_header):
                report = json.loads(subprocess.check_output([sys.executable, str(script)], cwd=root, env=env))
                self.assertEqual(report["revision"], git("rev-parse", "HEAD").decode().strip())
                by_path = {record["path"]: record for record in report["files"]}
                self.assertIs(by_path["source/x64_run.c"]["matches_revision_bytes"], expected_src)
                self.assertIs(by_path["include/fixture.h"]["matches_revision_bytes"], expected_header)
                self.assertEqual("do not match the recorded revision" in report["warning"], not (expected_src and expected_header))
                return report
            inventory(True, True)
            src.write_bytes(original + b"// unstaged\n")
            inventory(False, True)
            git("add", "--", "source/x64_run.c")
            inventory(False, True)
            git("commit", "-qm", "second")
            inventory(True, True)
            header.write_bytes(b"// changed\n")
            inventory(True, False)
            git("rm", "--cached", "include/fixture.h")
            git("commit", "-qm", "remove header")
            git("add", "--", "include/fixture.h")
            inventory(True, False)
            git("commit", "-qm", "add header")
            inventory(True, True)



class SignedClosureTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("gpg"), "GnuPG is required for a signed commit fixture")
    def test_signature_display_cannot_corrupt_author_history(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            home = root / "gnupg"
            home.mkdir(mode=0o700)
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"), GNUPGHOME=str(home))
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env, timeout=20)
            try:
                subprocess.run(["gpg", "--batch", "--pinentry-mode", "loopback", "--passphrase", "",
                                "--quick-generate-key", "Fixture <fixture@example.invalid>", "ed25519", "sign", "0"],
                               cwd=root, env=env, check=True, capture_output=True, timeout=30)
                (root / "source").mkdir()
                (root / "tools").mkdir()
                script = root / "tools/amd64_license_closure.py"
                shutil.copyfile(AUDIT, script)
                (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
                (root / "source/x64_run.c").write_text("// signed fixture\n", encoding="utf-8")
                git("init", "-q")
                git("config", "user.name", "Fixture")
                git("config", "user.email", "fixture@example.invalid")
                git("config", "gpg.format", "openpgp")
                git("add", "--", "source", "Makefile")
                git("commit", "-q", "-S", "-m", "signed")
                head = git("rev-parse", "HEAD").decode().strip()
                def inventory():
                    return json.loads(subprocess.check_output([sys.executable, str(script)], cwd=root, env=env, timeout=20))
                expected = inventory()
                self.assertEqual(expected["files"][0]["oldest_visible_commit"], head)
                self.assertEqual(expected["files"][0]["authors"], ["Fixture"])
                git("config", "log.showSignature", "true")
                contaminated = git("log", "--follow", "-z", "--format=%H%x00%an", "HEAD", "--", "source/x64_run.c")
                self.assertNotEqual(contaminated, (head + "\0Fixture\0").encode())
                self.assertEqual(inventory(), expected)
            finally:
                if shutil.which("gpgconf"):
                    subprocess.run(["gpgconf", "--kill", "gpg-agent"], env=env, capture_output=True, timeout=10)


class ClosurePathTests(unittest.TestCase):
    @unittest.skipUnless(os.name == "posix", "POSIX symlink fixture")
    def test_symlink_dependencies_are_not_inventoried(self):
        with tempfile.TemporaryDirectory() as directory:
            outer = Path(directory)
            root = outer / "repo"
            root.mkdir()
            external = outer / "external"
            external.mkdir()
            (external / "fixture.h").write_text("// copyright external fixture\n", encoding="utf-8")
            (external / "x64_run.c").write_text("// external source\n", encoding="utf-8")
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env, timeout=20)
            for name in ("tools", "source", "include"):
                (root / name).mkdir()
            script = root / "tools/amd64_license_closure.py"
            shutil.copyfile(AUDIT, script)
            (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
            src = root / "source/x64_run.c"
            hdr = root / "include/fixture.h"
            src.write_text('#include "fixture.h"\n', encoding="utf-8")
            hdr.write_text("// local fixture\n", encoding="utf-8")
            git("init", "-q")
            git("config", "user.name", "Fixture")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("add", "--", "source", "include", "Makefile")
            git("commit", "-qm", "baseline")
            def invoke():
                return subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                      capture_output=True, timeout=20)
            baseline = invoke()
            self.assertEqual(baseline.returncode, 0, baseline.stderr)
            for path, target in ((src, external / "x64_run.c"), (hdr, external / "fixture.h"),
                                 (root / "include", external)):
                with self.subTest(path=path.name):
                    saved = path.with_name(path.name + ".saved")
                    path.rename(saved)
                    try:
                        path.symlink_to(target, target_is_directory=target.is_dir())
                        refused = invoke()
                        self.assertNotEqual(refused.returncode, 0)
                        self.assertEqual(refused.stdout, b"")
                        self.assertIn(b"non-regular or symlink dependency", refused.stderr)
                    finally:
                        path.unlink()
                        saved.rename(path)
                    retry = invoke()
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(json.loads(retry.stdout), json.loads(baseline.stdout))



class ExactIndexClosureTests(unittest.TestCase):
    def test_tracked_directory_prefix_does_not_authorize_untracked_header(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env, timeout=20)
            for name in ("tools", "source", "include/fixture.h"):
                (root / name).mkdir(parents=True)
            script = root / "tools/amd64_license_closure.py"
            shutil.copyfile(AUDIT, script)
            (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
            (root / "source/x64_run.c").write_text('#include "fixture.h"\n', encoding="utf-8")
            hdr = root / "include/fixture.h"
            descendant = hdr / "tracked.txt"
            descendant.write_text("tracked descendant\n", encoding="utf-8")
            git("init", "-q")
            git("config", "user.name", "Fixture")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            git("add", "--", "source", "include", "Makefile")
            git("commit", "-qm", "baseline")
            descendant.unlink()
            hdr.rmdir()
            hdr.write_text("// untracked replacement\n", encoding="utf-8")
            self.assertEqual(git("--literal-pathspecs", "ls-files", "-z", "--", "include/fixture.h"),
                             b"include/fixture.h/tracked.txt\0")
            def invoke():
                return subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                      capture_output=True, timeout=20)
            refused = invoke()
            self.assertNotEqual(refused.returncode, 0)
            self.assertEqual(refused.stdout, b"")
            self.assertIn(b"dependency absent from Git index: include/fixture.h", refused.stderr)
            git("add", "-A", "--", "include")
            accepted = invoke()
            self.assertEqual(accepted.returncode, 0, accepted.stderr)
            record = next(r for r in json.loads(accepted.stdout)["files"] if r["path"] == "include/fixture.h")
            self.assertFalse(record["matches_revision_bytes"])


class MakeDollarClosureTests(unittest.TestCase):
    def test_make_escaped_dollars_identify_actual_header(self):
        for name in ('cost$.h', 'cost$$.h', 'cost$ space.h', 'ordinary.h'):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
                env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))
                def git(*args):
                    return subprocess.check_output(["git", *args], cwd=root, env=env, timeout=20)
                for folder in ('tools', 'source', 'include'):
                    (root / folder).mkdir()
                script = root / 'tools/amd64_license_closure.py'
                shutil.copyfile(AUDIT, script)
                (root / 'Makefile').write_text('X64_TEST = source/x64_run.c\n', encoding='utf-8')
                (root / 'source/x64_run.c').write_text('#include "' + name + '"\n', encoding='utf-8')
                actual = b'// SPDX-License-Identifier: MIT\n'
                (root / 'include' / name).write_bytes(actual)
                escaped = name.replace('$', '$$')
                if escaped != name:
                    (root / 'include' / escaped).write_bytes(b'// SPDX-License-Identifier: GPL-3.0-only\n')
                git('init', '-q')
                git('config', 'user.name', 'Fixture')
                git('config', 'user.email', 'fixture@example.invalid')
                git('config', 'commit.gpgsign', 'false')
                git('add', '--', 'source', 'include', 'Makefile')
                git('commit', '-qm', 'baseline')
                result = subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                        capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr)
                records = {r['path']: r for r in json.loads(result.stdout)['files']}
                self.assertEqual(set(records), {'source/x64_run.c', 'include/' + name})
                record = records['include/' + name]
                self.assertEqual(record['sha256'], hashlib.sha256(actual).hexdigest())
                self.assertEqual(record['spdx'], ['MIT'])
                self.assertTrue(record['matches_revision_bytes'])


class MakeLiteralClosureTests(unittest.TestCase):
    @unittest.skipUnless(os.name == 'posix', 'POSIX filenames')
    def test_compiler_dependency_names_are_not_shell_words(self):
        names = ["it's.h", 'double"quote.h', "pair'quoted'.h", 'hash#.h',
                 'cost$ space.h', 'colon:.h', 'ordinary.h',
                 'quoted"pair".h', "quoted' space'.h", 'quoted" space".h',
                 "quoted'$ space'.h", 'quoted"$$ space".h',
                 "a'b' $#.h", "ordinary $#.h"]
        macros = subprocess.check_output(['cc', '-dM', '-E', '-x', 'c', '-'], input=b'')
        if b'#define __GNUC__ ' in macros and b'#define __clang__ ' not in macros:
            names += ['back\\slash.h', 'back\\ space.h', 'back\\#.h', 'tab\tfile.h']
        for name in names:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
                env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=str(root / 'no-config'))
                def git(*args):
                    return subprocess.check_output(['git', *args], cwd=root, env=env, timeout=20)
                for folder in ('tools', 'source', 'include'):
                    (root / folder).mkdir()
                script = root / 'tools/amd64_license_closure.py'
                shutil.copyfile(AUDIT, script)
                (root / 'Makefile').write_text('X64_TEST = source/x64_run.c\n', encoding='utf-8')
                (root / 'source/x64_run.c').write_text('#include <' + name + '>\n', encoding='utf-8')
                actual = b'// SPDX-License-Identifier: MIT\n'
                (root / 'include' / name).write_bytes(actual)
                decoy = name.replace("'", '').replace('"', '').replace('\\', '')
                if decoy != name:
                    (root / 'include' / decoy).write_bytes(b'// SPDX-License-Identifier: GPL-3.0-only\n')
                git('init', '-q')
                git('config', 'user.name', 'Fixture')
                git('config', 'user.email', 'fixture@example.invalid')
                git('config', 'commit.gpgsign', 'false')
                git('add', '--', 'source', 'include', 'Makefile')
                git('commit', '-qm', 'baseline')
                result = subprocess.run([sys.executable, *(["-O"] if sys.flags.optimize else []), str(script)], cwd=root, env=env,
                                        capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr)
                records = {r['path']: r for r in json.loads(result.stdout)['files']}
                self.assertEqual(set(records), {'source/x64_run.c', 'include/' + name})
                record = records['include/' + name]
                self.assertEqual(record['sha256'], hashlib.sha256(actual).hexdigest())
                self.assertEqual(record['spdx'], ['MIT'])
                self.assertTrue(record['matches_revision_bytes'])



class WrappedMakeClosureTests(unittest.TestCase):
    @unittest.skipUnless(os.name == 'posix', 'POSIX filenames')
    def test_wrapped_compiler_closure_keeps_all_header_identities(self):
        macros = subprocess.check_output(['cc', '-dM', '-E', '-x', 'c', '-'], input=b'')
        if b'#define __GNUC__ ' not in macros or b'#define __clang__ ' in macros:
            self.skipTest('GCC dependency wrapping and backslash spelling')
        names = [
            'long-prefix-' + 'a' * 52 + '$.h',
            'back' + '\\' * 2 + ' space.h',
            'back' + '\\' * 3 + '#.h',
            'back' + '\\' * 2 + '\tfile.h',
            'quote\'and$$.h',
            'ordinary.h',
        ]
        for ordered in (names, list(reversed(names))):
            with self.subTest(order=ordered[0]), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
                env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=str(root / 'no-config'))
                def git(*args):
                    return subprocess.check_output(['git', *args], cwd=root, env=env, timeout=20)
                for folder in ('tools', 'source', 'include'):
                    (root / folder).mkdir()
                script = root / 'tools/amd64_license_closure.py'
                shutil.copyfile(AUDIT, script)
                (root / 'Makefile').write_text('X64_TEST = source/x64_run.c\n', encoding='utf-8')
                (root / 'source/x64_run.c').write_text(''.join('#include <' + name + '>\n' for name in ordered), encoding='utf-8')
                expected = {}
                for index, name in enumerate(names):
                    actual = f'// SPDX-License-Identifier: MIT\n// fixture {index}\n'.encode()
                    (root / 'include' / name).write_bytes(actual)
                    expected['include/' + name] = hashlib.sha256(actual).hexdigest()
                    decoy = name.replace('\\', '').replace("'", '').replace('$', '$$')
                    if decoy != name:
                        (root / 'include' / decoy).write_bytes(b'// SPDX-License-Identifier: GPL-3.0-only\n')
                git('init', '-q')
                git('config', 'user.name', 'Fixture')
                git('config', 'user.email', 'fixture@example.invalid')
                git('config', 'commit.gpgsign', 'false')
                git('add', '--', 'source', 'include', 'Makefile')
                git('commit', '-qm', 'baseline')
                deps = subprocess.check_output(['cc', '-std=c11', '-Iinclude', '-MM', 'source/x64_run.c'], cwd=root, env=env, timeout=20)
                self.assertGreaterEqual(deps.count(b'\\\n'), 2, deps)
                result = subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                        capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr)
                records = {r['path']: r for r in json.loads(result.stdout)['files']}
                self.assertEqual(set(records), {'source/x64_run.c', *expected})
                for path, digest in expected.items():
                    self.assertEqual(records[path]['sha256'], digest)
                    self.assertEqual(records[path]['spdx'], ['MIT'])
                    self.assertTrue(records[path]['matches_revision_bytes'])



class TrailingBackslashClosureTests(unittest.TestCase):
    @unittest.skipUnless(os.name == 'posix', 'POSIX filenames')
    def test_terminal_backslash_and_ambiguous_dependency_separator(self):
        macros = subprocess.check_output(['cc', '-dM', '-E', '-x', 'c', '-'], input=b'')
        if b'#define __GNUC__ ' not in macros or b'#define __clang__ ' in macros:
            self.skipTest('GCC literal trailing backslash spelling')
        for count in (1, 2, 3):
            for ambiguous in (False, True):
                if ambiguous and count % 2 == 0:
                    continue
                with self.subTest(count=count, ambiguous=ambiguous), tempfile.TemporaryDirectory() as directory:
                    root = Path(directory)
                    env = {k: v for k, v in os.environ.items() if not k.startswith('GIT_')}
                    env.update(GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=str(root / 'no-config'))
                    def git(*args):
                        return subprocess.check_output(['git', *args], cwd=root, env=env, timeout=20)
                    for folder in ('tools', 'source', 'include'):
                        (root / folder).mkdir()
                    script = root / 'tools/amd64_license_closure.py'
                    shutil.copyfile(AUDIT, script)
                    (root / 'Makefile').write_text('X64_TEST = source/x64_run.c\n', encoding='utf-8')
                    name = 'terminal' + '\\' * count
                    actual = b'// SPDX-License-Identifier: MIT\n'
                    (root / 'include' / name).write_bytes(actual)
                    (root / 'include' / name[:-1]).write_bytes(b'// SPDX-License-Identifier: GPL-3.0-only\n')
                    src = '#include <' + name + '>\n'
                    if ambiguous:
                        src += '#include <other.h>\n'
                        (root / 'include/other.h').write_bytes(b'// SPDX-License-Identifier: BSD-2-Clause\n')
                        decoy = root / 'include' / ('terminal' + '\\' * (count // 2) + ' include/other.h')
                        decoy.parent.mkdir()
                        decoy.write_bytes(b'// SPDX-License-Identifier: GPL-3.0-only\n')
                    (root / 'source/x64_run.c').write_text(src, encoding='utf-8')
                    git('init', '-q')
                    git('config', 'user.name', 'Fixture')
                    git('config', 'user.email', 'fixture@example.invalid')
                    git('config', 'commit.gpgsign', 'false')
                    git('add', '--', 'source', 'include', 'Makefile')
                    git('commit', '-qm', 'baseline')
                    deps = subprocess.check_output(['cc', '-std=c11', '-Iinclude', '-MM', 'source/x64_run.c'], cwd=root, env=env, timeout=20)
                    self.assertIn(os.fsencode('include/' + name) + (b' include/other.h\n' if ambiguous else b'\n'), deps)
                    result = subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                            capture_output=True, timeout=20)
                    if ambiguous:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, b'')
                        self.assertIn(b'ambiguous compiler dependency separator', result.stderr)
                    else:
                        self.assertEqual(result.returncode, 0, result.stderr)
                        records = {r['path']: r for r in json.loads(result.stdout)['files']}
                        self.assertEqual(set(records), {'source/x64_run.c', 'include/' + name})
                        record = records['include/' + name]
                        self.assertEqual(record['sha256'], hashlib.sha256(actual).hexdigest())
                        self.assertEqual(record['spdx'], ['MIT'])
                        self.assertTrue(record['matches_revision_bytes'])


if __name__ == "__main__":
    unittest.main()
