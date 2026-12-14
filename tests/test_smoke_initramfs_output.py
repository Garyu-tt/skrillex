# SPDX-License-Identifier: GPL-3.0-or-later
"""CLI regression for distinct smoke initramfs and ELF outputs."""
import gzip
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_smoke_initramfs.py"
EXPECTED = "f2592e735199e58e78e55c703c748d92ec10d9fda0db09913ca5bce53a3aaf0b"


class OutputTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.archive = self.root / "archive.gz"
        self.elf = self.root / "init.elf"

    def run_cli(self, *args):
        return subprocess.run([sys.executable, str(SCRIPT), str(self.archive), *map(str, args)],
                              capture_output=True, timeout=10)

    def assert_refusal(self, other):
        result = self.run_cli("--init-elf", other)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn(b"must be different files", result.stderr)
        self.assertEqual(self.archive.read_bytes(), b"preserve")
        self.assertEqual(other.read_bytes(), b"preserve")

    def test_same_path(self):
        self.archive.write_bytes(b"preserve")
        self.assert_refusal(self.archive)

    def test_hard_link(self):
        self.archive.write_bytes(b"preserve")
        try:
            os.link(self.archive, self.elf)
        except OSError as error:
            self.skipTest(f"hard links unavailable: {error}")
        self.assert_refusal(self.elf)
        self.assertTrue(self.archive.samefile(self.elf))

    def test_symbolic_link(self):
        self.archive.write_bytes(b"preserve")
        try:
            self.elf.symlink_to(self.archive)
        except OSError as error:
            self.skipTest(f"symbolic links unavailable: {error}")
        self.assert_refusal(self.elf)
        self.assertTrue(self.elf.is_symlink())

    def test_distinct_outputs(self):
        for existing in (False, True):
            with self.subTest(existing=existing):
                if existing:
                    self.archive.write_bytes(b"old archive")
                    self.elf.write_bytes(b"old elf")
                result = self.run_cli("--init-elf", self.elf)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(hashlib.sha256(gzip.decompress(self.archive.read_bytes())).hexdigest(), EXPECTED)
                elf = self.elf.read_bytes()
                self.assertTrue(elf.startswith(b"\x7fELF"))
                self.assertIn(elf, gzip.decompress(self.archive.read_bytes()))

    def test_archive_only(self):
        result = self.run_cli()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(hashlib.sha256(gzip.decompress(self.archive.read_bytes())).hexdigest(), EXPECTED)
        self.assertFalse(self.elf.exists())


if __name__ == "__main__":
    unittest.main()
