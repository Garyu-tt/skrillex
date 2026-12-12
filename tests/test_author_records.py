#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Ensure Unicode line separators inside Git author names are not record separators."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class AuthorRecords(unittest.TestCase):
    def test_author_record_boundaries(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            names = ["Normal", "First\u0085Last", "First\u2028Last", "First\u2029Last", "Normal"]
            path = root / "source.txt"
            for i, name in enumerate(names):
                git("config", "user.name", name)
                path.write_text(f"revision {i}\n", encoding="utf-8")
                git("add", "--", "source.txt")
                git("commit", "-qm", f"revision {i}")
            expected = sorted({f"{name} <fixture@example.invalid>" for name in names})
            # Verify the fixture actually contains these names, with no lossy
            # transformations by Git's config or identity handling.
            raw = git("log", "-z", "--format=%aN <%aE>").decode("utf-8")
            self.assertEqual(sorted(set(raw.split("\0")[:-1])), expected)
            report = json.loads(subprocess.check_output(
                [sys.executable, str(AUDIT)], cwd=root, env=env))
            self.assertEqual(len(report["files"]), 1)
            self.assertEqual(report["files"][0]["git_authors"], expected)
            self.assertEqual(report["files"][0]["review"], "unverified")


if __name__ == "__main__":
    unittest.main()
