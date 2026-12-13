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
            # Hiding root diffs in local config must not hide original authors.
            git("config", "log.showRoot", "false")
            self.assertEqual(len(git("log", "--follow", "--format=%H", "--", "source/x64_run.c").splitlines()), 1)
            self.assertEqual(inventory()[0], expected)
            git("config", "--unset", "log.showRoot")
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


if __name__ == "__main__":
    unittest.main()
