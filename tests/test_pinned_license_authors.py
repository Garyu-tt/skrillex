#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Keep pinned license inventory independent of mutable mailmap aliases."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class PinnedLicenseAuthors(unittest.TestCase):
    def test_raw_authors_and_blobs_are_pinned_to_commit(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            git("init", "-q")
            git("config", "user.name", "Original")
            git("config", "user.email", "original@example.invalid")
            git("config", "commit.gpgsign", "false")
            (root / "fixture.c").write_text("// SPDX-License-Identifier: MIT\n", encoding="utf-8")
            git("add", "--", "fixture.c")
            git("commit", "-qm", "original")
            revision = git("rev-parse", "HEAD").decode().strip()

            def audit():
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", revision], cwd=root, env=env))

            expected = audit()
            self.assertEqual(expected["revision"], revision)
            self.assertEqual(expected["files"][0]["git_authors"], ["Original <original@example.invalid>"])
            self.assertEqual(expected["files"][0]["review"], "unverified")
            for alias in ("Working Tree", "Configured File", "Committed Later"):
                with self.subTest(alias=alias):
                    mapping = f"{alias} <alias@example.invalid> <original@example.invalid>\n"
                    if alias == "Working Tree":
                        (root / ".mailmap").write_text(mapping, encoding="utf-8")
                    elif alias == "Configured File":
                        (root / ".mailmap").unlink()
                        (root / "aliases").write_text(mapping, encoding="utf-8")
                        git("config", "mailmap.file", str(root / "aliases"))
                    else:
                        git("config", "--unset", "mailmap.file")
                        (root / ".mailmap").write_text(mapping, encoding="utf-8")
                        (root / "fixture.c").write_text("changed\n", encoding="utf-8")
                        git("add", "--", ".mailmap", "fixture.c")
                        git("commit", "-qm", "later")
                    self.assertEqual(audit(), expected)


if __name__ == "__main__":
    unittest.main()
