# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the initramfs CLI with distinct and aliased output paths."""
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_smoke_initramfs.py"


class SmokeInitramfsOutputs(unittest.TestCase):
    def invoke(self, output, elf=None):
        command = [sys.executable, str(SCRIPT), str(output)]
        if elf is not None:
            command.extend(("--init-elf", str(elf)))
        return subprocess.run(command, capture_output=True, check=False)

    def assert_refused(self, output, elf):
        result = self.invoke(output, elf)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"must be different files", result.stderr)
        self.assertEqual(output.read_bytes(), b"original")
        self.assertEqual(elf.read_bytes(), b"original")

    def test_same_path(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "output"
            output.write_bytes(b"original")
            self.assert_refused(output, output)

    def test_hard_link(self):
        with tempfile.TemporaryDirectory() as directory:
            output, elf = (Path(directory) / name for name in ("archive", "elf"))
            output.write_bytes(b"original")
            try:
                os.link(output, elf)
            except (OSError, NotImplementedError) as error:
                self.skipTest(str(error))
            self.assert_refused(output, elf)

    def test_symlink(self):
        with tempfile.TemporaryDirectory() as directory:
            output, elf = (Path(directory) / name for name in ("archive", "elf"))
            output.write_bytes(b"original")
            try:
                elf.symlink_to(output)
            except (OSError, NotImplementedError) as error:
                self.skipTest(str(error))
            self.assert_refused(output, elf)

    def test_distinct_paths(self):
        for existing in (False, True):
            with self.subTest(existing=existing), tempfile.TemporaryDirectory() as directory:
                output, elf = (Path(directory) / name for name in ("archive", "elf"))
                if existing:
                    output.write_bytes(b"old archive")
                    elf.write_bytes(b"old elf")
                result = self.invoke(output, elf)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertTrue(elf.read_bytes().startswith(b"\x7fELF"))
                self.assertIn(elf.read_bytes(), gzip.decompress(output.read_bytes()))

    def test_archive_only(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "archive"
            result = self.invoke(output)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn(b"SKRILLEX_INIT_OK\n", gzip.decompress(output.read_bytes()))


if __name__ == "__main__":
    unittest.main()
