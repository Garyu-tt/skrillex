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


class ClosurePathTests(unittest.TestCase):
    @unittest.skipIf(os.name == "nt", "requires POSIX symbolic links")
    def test_reject_misattributed_symlink_content(self):
        for case in ("tracked link", "working-tree link", "parent link", "index link"):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
                env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

                def git(*args):
                    return subprocess.check_output(["git", *args], cwd=root, env=env)

                def audit():
                    return subprocess.run([sys.executable, str(script)], cwd=root, env=env,
                                          capture_output=True)

                for name in ("tools", "source", "include", "untracked"):
                    (root / name).mkdir()
                script = root / "tools/amd64_license_closure.py"
                shutil.copyfile(AUDIT, script)
                (root / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
                (root / "source/x64_run.c").write_text('#include "fixture.h"\n', encoding="utf-8")
                header = root / "include/fixture.h"
                header.write_text("// original\n", encoding="utf-8")
                target = root / "untracked/fixture.h"
                target.write_text("// SPDX-License-Identifier: MIT\n", encoding="utf-8")
                git("init", "-q")
                git("config", "user.email", "fixture@example.invalid")
                git("config", "user.name", "Original Author")
                git("config", "commit.gpgsign", "false")
                git("add", "--", "source", "include", "Makefile")
                git("commit", "-qm", "original")
                initial = audit()
                self.assertEqual(initial.returncode, 0, initial.stderr)
                baseline = json.loads(initial.stdout)
                if case == "parent link":
                    header.unlink()
                    header.parent.rmdir()
                    header.parent.symlink_to("untracked", target_is_directory=True)
                else:
                    header.unlink()
                    header.symlink_to("../untracked/fixture.h")
                    if case in ("tracked link", "index link"):
                        git("add", "--", "include/fixture.h")
                    if case == "tracked link":
                        git("commit", "-qm", "link")
                    elif case == "index link":
                        header.unlink()
                        header.write_bytes(target.read_bytes())
                result = audit()
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stdout, b"")
                self.assertIn(b"non-regular dependency", result.stderr)
                # Restoring a normal tracked file recovers the audit.
                if case == "parent link":
                    header.parent.unlink()
                    header.parent.mkdir()
                elif header.is_symlink():
                    header.unlink()
                header.write_text("// original\n", encoding="utf-8")
                git("add", "--", "include/fixture.h")
                restored = audit()
                self.assertEqual(restored.returncode, 0, restored.stderr)
                report = json.loads(restored.stdout)
                self.assertEqual([f["sha256"] for f in report["files"]],
                                 [f["sha256"] for f in baseline["files"]])


if __name__ == "__main__":
    unittest.main()
