#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""CLI regression for distinct smoke initramfs and ELF outputs."""
import gzip
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'tools/linux/make_smoke_initramfs.py'


class OutputTests(unittest.TestCase):
    def test_aliases_and_distinct_outputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / 'initramfs.gz'
            elf = Path(tmp) / 'init.elf'
            sentinel = b'original output'
            archive.write_bytes(sentinel)
            elf.hardlink_to(archive)
            def run(path):
                return subprocess.run([sys.executable, str(SCRIPT), str(archive), '--init-elf', str(path)],
                                      capture_output=True, timeout=10)
            for path in (archive, elf):
                result = run(path)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(b'must be different files', result.stderr)
                self.assertEqual(archive.read_bytes(), sentinel)
                self.assertEqual(elf.read_bytes(), sentinel)
            self.assertTrue(elf.samefile(archive))
            elf.unlink()
            self.assertEqual(run(elf).returncode, 0)
            self.assertTrue(elf.read_bytes().startswith(b'\x7fELF'))
            self.assertIn(elf.read_bytes(), gzip.decompress(archive.read_bytes()))
            self.assertFalse(elf.samefile(archive))
            # Existing distinct outputs remain supported.
            self.assertEqual(run(elf).returncode, 0)
            self.assertIn(elf.read_bytes(), gzip.decompress(archive.read_bytes()))


if __name__ == '__main__':
    unittest.main()
