# SPDX-License-Identifier: GPL-3.0-or-later
"""CLI regressions for smoke initramfs output identity."""
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from make_smoke_initramfs import make_init, make_initramfs

SCRIPT = Path(__file__).with_name("make_smoke_initramfs.py")


class OutputIdentityTests(unittest.TestCase):
    def invoke(self, output, elf):
        return subprocess.run([sys.executable, str(SCRIPT), str(output),
                               "--init-elf", str(elf)], capture_output=True,
                              timeout=10, check=False)

    def assert_refused(self, output, elf):
        result = self.invoke(output, elf)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertIn(b"must be different files", result.stderr)
        self.assertEqual(output.read_bytes(), b"untouched")
        self.assertEqual(elf.read_bytes(), b"untouched")

    def test_same_path(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "archive"
            output.write_bytes(b"untouched")
            self.assert_refused(output, output)

    def test_hard_link(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "archive"
            elf = Path(directory) / "init"
            output.write_bytes(b"untouched")
            try:
                os.link(output, elf)
            except (OSError, NotImplementedError) as error:
                self.skipTest(f"hard links unavailable: {error}")
            self.assert_refused(output, elf)
            self.assertTrue(output.samefile(elf))

    def test_symbolic_link(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "archive"
            elf = Path(directory) / "init"
            output.write_bytes(b"untouched")
            try:
                elf.symlink_to(output)
            except (OSError, NotImplementedError) as error:
                self.skipTest(f"symbolic links unavailable: {error}")
            self.assert_refused(output, elf)
            self.assertTrue(elf.is_symlink())

    def test_distinct_outputs_new_and_existing(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "archive"
            elf = Path(directory) / "init"
            for _ in range(2):
                result = self.invoke(output, elf)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(elf.read_bytes(), make_init())
                self.assertEqual(output.read_bytes(), make_initramfs(make_init()))
                self.assertIn(make_init(), gzip.decompress(output.read_bytes()))
                self.assertFalse(output.samefile(elf))


if __name__ == "__main__":
    unittest.main()
