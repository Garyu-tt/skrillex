#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Keep one author record per Git commit despite Unicode line separators."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class LicenseAuditUnicode(unittest.TestCase):
    def test_unicode_author_names_remain_single_records(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env, timeout=20)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            names = ["Ordinary", "Next\u0085Line", "Line\u2028Separator", "Paragraph\u2029Separator"]
            for index, name in enumerate(names):
                git("config", "user.name", name)
                (root / "source.txt").write_text(f"revision {index}\n", encoding="utf-8")
                git("add", "--", "source.txt")
                git("commit", "-qm", f"revision {index}")
            expected = sorted(name + " <fixture@example.invalid>" for name in names)
            self.assertEqual(sorted(git("log", "-z", "--format=%an <%ae>", "--", "source.txt").decode().strip("\0").split("\0")), expected)
            report = json.loads(subprocess.check_output([sys.executable, str(AUDIT)], cwd=root, env=env, timeout=20))
            self.assertEqual(report["revision"], git("rev-parse", "HEAD").decode().strip())
            self.assertEqual(len(report["files"]), 1)
            self.assertEqual(report["files"][0]["git_authors"], expected)


if __name__ == "__main__":
    unittest.main()
