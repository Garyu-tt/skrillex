#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the smoke-initramfs CLI on disposable output paths."""
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import make_smoke_initramfs as smoke


class OutputPaths(unittest.TestCase):
    def run_cli(self, output, elf):
        return subprocess.run(
            [sys.executable, str(Path(smoke.__file__).resolve()), str(output),
             "--init-elf", str(elf)], capture_output=True, timeout=10,
        )

    def test_refuse_aliases_before_writing(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "archive"
            output.write_bytes(b"original archive")
            hardlink = Path(tmp) / "hardlink"
            os.link(output, hardlink)
            for alias in (output, hardlink):
                with self.subTest(alias=alias.name):
                    result = self.run_cli(output, alias)
                    self.assertEqual(result.returncode, 2)
                    self.assertIn(b"must be different files", result.stderr)
                    self.assertEqual(output.read_bytes(), b"original archive")
                    self.assertEqual(alias.read_bytes(), b"original archive")

    def test_distinct_new_and_existing_outputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            output, elf = Path(tmp) / "archive", Path(tmp) / "init"
            for _ in range(2):
                result = self.run_cli(output, elf)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(elf.read_bytes(), smoke.make_init())
                self.assertEqual(output.read_bytes(), smoke.make_initramfs(elf.read_bytes()))
                self.assertIn(elf.read_bytes(), gzip.decompress(output.read_bytes()))


if __name__ == "__main__":
    unittest.main()
