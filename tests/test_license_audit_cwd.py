#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The license inventory covers the selected revision from every worktree directory."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools" / "license_audit.py"


class LicenseAuditCwd(unittest.TestCase):
    def test_nested_invocation_is_repository_wide_for_head_and_old_ref(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, env=env)

            def report(cwd, ref):
                return json.loads(subprocess.check_output(
                    [sys.executable, str(AUDIT), "--ref", ref], cwd=cwd, env=env))

            git("init", "-q")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "user.name", "Original")
            git("config", "commit.gpgsign", "false")
            nested = root / "sub dir" / "deep"
            nested.mkdir(parents=True)
            (root / "root.txt").write_text("root\n", encoding="utf-8")
            (nested / "a[1].txt").write_text("nested\n", encoding="utf-8")
            git("add", "--", ".")
            git("commit", "-qm", "initial")
            old = git("rev-parse", "HEAD").decode().strip()
            git("config", "user.name", "Later")
            (root / "root.txt").write_text("updated\n", encoding="utf-8")
            git("add", "--", "root.txt")
            git("commit", "-qm", "update root")
            for ref in ("HEAD", old):
                expected = report(root, ref)
                records = {item["path"]: item for item in expected["files"]}
                self.assertEqual(set(records), {"root.txt", "sub dir/deep/a[1].txt"})
                self.assertEqual(records["root.txt"]["git_authors"],
                                 (["Later <fixture@example.invalid>"] if ref == "HEAD" else [])
                                 + ["Original <fixture@example.invalid>"])
                self.assertEqual(records["sub dir/deep/a[1].txt"]["git_authors"],
                                 ["Original <fixture@example.invalid>"])
                for cwd in (nested.parent, nested):
                    with self.subTest(ref=ref, cwd=cwd):
                        self.assertEqual(report(cwd, ref), expected)


if __name__ == "__main__":
    unittest.main()
