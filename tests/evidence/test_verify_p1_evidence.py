# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from verify_p1_evidence import verify


class EvidenceTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.repo = self.temp.name
        self.git("init", "-q")
        self.directory = Path(self.repo) / "evidence"
        self.directory.mkdir()
        (self.directory / "a.log").write_bytes(b"test\n")
        self.line = hashlib.sha256(b"test\n").hexdigest().encode() + b"  a.log\n"

    def git(self, *args):
        return subprocess.check_output(["git", "-C", self.repo, *args])

    def seal(self, manifest):
        (self.directory / "SHA256SUMS").write_bytes(manifest)
        self.git("add", "--", "evidence")
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                 "commit", "-qm", "fixture")

    def test_exact_commit_not_worktree(self):
        self.seal(self.line)
        (self.directory / "a.log").write_bytes(b"changed")
        self.assertEqual(verify(self.repo, "HEAD", "evidence")[1], 1)

    def test_unlisted_blob(self):
        (self.directory / "extra").write_bytes(b"unlisted")
        self.seal(self.line)
        with self.assertRaisesRegex(ValueError, "coverage"):
            verify(self.repo, "HEAD", "evidence")

    def test_duplicate_entry(self):
        self.seal(self.line * 2)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            verify(self.repo, "HEAD", "evidence")

    def test_wrong_digest(self):
        self.seal(b"0" * 64 + b"  a.log\n")
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            verify(self.repo, "HEAD", "evidence")

    def test_missing_entry(self):
        self.seal(self.line.replace(b"a.log", b"missing.log"))
        with self.assertRaisesRegex(ValueError, "coverage"):
            verify(self.repo, "HEAD", "evidence")

    def test_noncanonical_path(self):
        self.seal(self.line.replace(b"a.log", b"../a.log"))
        with self.assertRaisesRegex(ValueError, "invalid"):
            verify(self.repo, "HEAD", "evidence")

    def test_missing_lf(self):
        self.seal(self.line.rstrip(b"\n"))
        with self.assertRaisesRegex(ValueError, "LF"):
            verify(self.repo, "HEAD", "evidence")

    def test_symlink(self):
        (self.directory / "a.log").unlink()
        (self.directory / "a.log").symlink_to("outside")
        self.seal(self.line)
        with self.assertRaisesRegex(ValueError, "non-regular"):
            verify(self.repo, "HEAD", "evidence")


if __name__ == "__main__":
    unittest.main()
