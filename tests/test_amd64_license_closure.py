# SPDX-License-Identifier: GPL-2.0-or-later
"""Real-Git regression for AMD64 closure author history framing."""
import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[1] / "tools/amd64_license_closure.py"


class HistoryTest(unittest.TestCase):
    def test_author_records(self):
        original = Path.cwd()
        self.addCleanup(os.chdir, original)
        spec = importlib.util.spec_from_file_location("closure_tool", SCRIPT)
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        with tempfile.TemporaryDirectory() as temp:
            try:
                os.chdir(temp)
                def git(*args, env=None):
                    return subprocess.check_output(["git", *args], env=env).decode("utf-8").strip()
                git("init", "-q")
                git("config", "user.name", "Committer")
                git("config", "user.email", "test@example.invalid")
                git("config", "commit.gpgsign", "false")
                git("config", "i18n.logOutputEncoding", "ISO-8859-1")
                git("config", "log.showSignature", "true")
                path = Path("source/x64_run.c")
                path.parent.mkdir()
                authors = ["José", "A\u2028B", "C\u0085D"]
                commits = []
                for index, author in enumerate(authors):
                    path.write_text(f"/* SPDX-License-Identifier: GPL-2.0-or-later */\nint value = {index};\n", encoding="utf-8")
                    git("add", "--", str(path))
                    env = {**os.environ, "GIT_AUTHOR_NAME": author,
                           "GIT_AUTHOR_EMAIL": "author@example.invalid"}
                    git("commit", "-qm", f"revision {index}", env=env)
                    commits.append(git("rev-parse", "HEAD"))
                with patch.object(tool, "closure", return_value=[path.as_posix()]):
                    report = tool.inventory()
                self.assertEqual(report["revision"], commits[-1])
                self.assertEqual(len(report["files"]), 1)
                record = report["files"][0]
                self.assertEqual(record["authors"], sorted(authors))
                self.assertEqual(record["oldest_visible_commit"], commits[0])
                self.assertEqual(record["review"], "unverified")
            finally:
                os.chdir(original)


if __name__ == "__main__":
    unittest.main()
