#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise CLI output separation without executing a guest."""
import gzip
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_smoke_initramfs.py"

class SmokeInitramfs(unittest.TestCase):
    def run_builder(self, archive, elf):
        return subprocess.run([sys.executable, str(SCRIPT), str(archive),
                               "--init-elf", str(elf)], capture_output=True, timeout=5)

    def test_same_path_refused_without_overwrite(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "out"
            path.write_bytes(b"preserve")
            self.assertNotEqual(self.run_builder(path, path).returncode, 0)
            self.assertEqual(path.read_bytes(), b"preserve")

    def test_hardlink_alias_refused_without_overwrite(self):
        with tempfile.TemporaryDirectory() as d:
            archive = Path(d) / "archive"
            elf = Path(d) / "elf"
            archive.write_bytes(b"preserve")
            os.link(archive, elf)
            self.assertNotEqual(self.run_builder(archive, elf).returncode, 0)
            self.assertEqual(archive.read_bytes(), b"preserve")
            self.assertEqual(elf.read_bytes(), b"preserve")

    def test_symlink_alias_refused_without_overwrite(self):
        with tempfile.TemporaryDirectory() as d:
            archive = Path(d) / "archive"
            elf = Path(d) / "elf"
            archive.write_bytes(b"preserve")
            elf.symlink_to(archive)
            self.assertNotEqual(self.run_builder(archive, elf).returncode, 0)
            self.assertEqual(archive.read_bytes(), b"preserve")
            self.assertTrue(elf.is_symlink())

    def test_distinct_outputs_keep_original_witness(self):
        with tempfile.TemporaryDirectory() as d:
            archive = Path(d) / "archive"
            elf = Path(d) / "elf"
            archive.write_bytes(b"old archive")
            elf.write_bytes(b"old elf")
            result = self.run_builder(archive, elf)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(hashlib.sha256(elf.read_bytes()).hexdigest(),
                             "bbb5eb5267422552fa379af66d79fd76c3ca0cec3a5d37cd2fef7c680fface88")
            self.assertIn(elf.read_bytes(), gzip.decompress(archive.read_bytes()))
            self.assertEqual(gzip.decompress(archive.read_bytes())[:6], b"070701")

if __name__ == "__main__":
    unittest.main()
