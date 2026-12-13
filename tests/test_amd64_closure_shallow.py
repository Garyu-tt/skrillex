# SPDX-License-Identifier: GPL-2.0-or-later
"""The AMD64 closure must not publish a truncated author inventory."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

AUDIT = Path(__file__).resolve().parents[1] / "tools/amd64_license_closure.py"


class ClosureShallowTests(unittest.TestCase):
    def test_refuse_shallow_history_then_recover(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source-repo"
            source.mkdir()
            env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
            env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "no-config"))

            def git(cwd, *args):
                return subprocess.check_output(["git", *args], cwd=cwd, env=env)

            (source / "source").mkdir()
            (source / "include").mkdir()
            (source / "Makefile").write_text("X64_TEST = source/x64_run.c\n", encoding="utf-8")
            code = source / "source/x64_run.c"
            code.write_text('// SPDX-License-Identifier: MIT\n#include "fixture.h"\n', encoding="utf-8")
            (source / "include/fixture.h").write_text("// fixture\n", encoding="utf-8")
            git(source, "init", "-q")
            git(source, "config", "user.email", "fixture@example.invalid")
            git(source, "config", "commit.gpgsign", "false")
            git(source, "config", "user.name", "First")
            git(source, "add", "--", "source", "include", "Makefile")
            git(source, "commit", "-qm", "first")
            oldest = git(source, "rev-parse", "HEAD").decode().strip()
            git(source, "config", "user.name", "Second")
            code.write_text(code.read_text(encoding="utf-8") + "// second\n", encoding="utf-8")
            git(source, "add", "--", "source/x64_run.c")
            git(source, "commit", "-qm", "second")

            def audit(repo):
                (repo / "tools").mkdir(exist_ok=True)
                script = repo / "tools/amd64_license_closure.py"
                shutil.copyfile(AUDIT, script)
                return subprocess.run([sys.executable, str(script)], cwd=repo, env=env,
                                      capture_output=True, text=True, timeout=30)

            full = audit(source)
            self.assertEqual(full.returncode, 0, full.stderr)
            expected = json.loads(full.stdout)
            record = next(f for f in expected["files"] if f["path"] == "source/x64_run.c")
            self.assertEqual(record["authors"], ["First", "Second"])
            self.assertEqual(record["oldest_visible_commit"], oldest)
            shallow = root / "shallow"
            git(root, "clone", "-q", "--depth=1", source.as_uri(), str(shallow))
            self.assertEqual(git(shallow, "rev-parse", "--is-shallow-repository").strip(), b"true")
            refused = audit(shallow)
            self.assertNotEqual(refused.returncode, 0)
            self.assertEqual(refused.stdout, "")
            self.assertIn("shallow Git history", refused.stderr)
            git(shallow, "fetch", "-q", "--unshallow")
            self.assertEqual(git(shallow, "rev-parse", "--is-shallow-repository").strip(), b"false")
            recovered = audit(shallow)
            self.assertEqual(recovered.returncode, 0, recovered.stderr)
            self.assertEqual(json.loads(recovered.stdout), expected)


if __name__ == "__main__":
    unittest.main()
