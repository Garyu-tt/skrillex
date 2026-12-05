#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""CLI regressions for bounded regular-file-only launcher input."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

PACKER = Path(__file__).resolve().parents[1] / 'tools/exoboot/pack_launcher.py'

class RegularInputTests(unittest.TestCase):
    def run_pack(self, raw, output):
        return subprocess.run([sys.executable, str(PACKER), str(raw), str(output)],
                              capture_output=True, text=True, timeout=2)

    @unittest.skipUnless(hasattr(os, 'mkfifo'), 'POSIX FIFO required')
    def test_fifo_and_fifo_symlink_refused_without_output_change(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fifo, link, output = root/'pipe', root/'link', root/'output'
            os.mkfifo(fifo)
            link.symlink_to(fifo)
            output.write_bytes(b'unchanged')
            for raw in (fifo, link):
                with self.subTest(raw=raw):
                    result = self.run_pack(raw, output)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn('raw launcher must be a regular file', result.stderr)
                    self.assertEqual(output.read_bytes(), b'unchanged')

    def test_regular_input_and_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw, output = root/'raw', root/'output'
            raw.write_bytes(bytes(range(17)))
            result = self.run_pack(raw, output)
            self.assertEqual(result.returncode, 0, result.stderr)
            expected = raw.read_bytes() + bytes(15) + b'SKRHAND1\x01\x00\x00\x00' + bytes(132)
            self.assertEqual(output.read_bytes(), expected)
            raw.write_bytes(bytes(0x30000-144+1))
            result = self.run_pack(raw, output)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn('launcher exceeds Exoboot payload limit', result.stderr)
            self.assertEqual(output.read_bytes(), expected)

    @unittest.skipUnless(os.name == 'posix', 'POSIX symlink required')
    def test_regular_symlink_remains_supported(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw, link, output = root/'raw', root/'link', root/'output'
            raw.write_bytes(b'abc')
            link.symlink_to(raw)
            result = self.run_pack(link, output)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(output.read_bytes()[:3], b'abc')

if __name__ == '__main__':
    unittest.main()
