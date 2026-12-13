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

            # Replace the historical commit with the same tree and a different
            # author. The normal Git view changes, but the audit must not.
            tree = git("rev-parse", oldest + "^{tree}").decode().strip()
            replacement = git("-c", "user.name=Replacement", "commit-tree",
                              tree, "-m", "replacement").decode().strip()
            git("replace", oldest, replacement)
            self.assertEqual(git("log", "-1", "--format=%an", oldest), b"Replacement\n")
            self.assertEqual(inventory()[0], expected)
            git("replace", "-d", oldest)
            self.assertEqual(inventory()[0], expected)


if __name__ == "__main__":
    unittest.main()
