#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression for the host-side bzImage header probe."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_arch_grub_bundle.py"


class KernelInput(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.kernel = Path(self.temp.name) / "vmlinuz"

    def probe(self):
        return subprocess.run([
            sys.executable, "-c",
            "import pathlib,runpy,sys; "
            "runpy.run_path(sys.argv[1])['require_x64_bzimage'](pathlib.Path(sys.argv[2]))",
            str(SCRIPT), str(self.kernel),
        ], capture_output=True, text=True, timeout=5)

    def test_valid_header(self):
        header = bytearray(0x238)
        header[0x1fe:0x200] = bytes.fromhex("55aa")
        header[0x202:0x206] = b"HdrS"
        header[0x206:0x208] = (0x20c).to_bytes(2, "little")
        header[0x211] = 1
        header[0x236] = 1
        self.kernel.write_bytes(header)
        self.assertEqual(self.probe().returncode, 0)

    def test_truncated_header(self):
        self.kernel.write_bytes(b"HdrS")
        result = self.probe()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not a supported x86-64 Linux bzImage", result.stderr)

    @unittest.skipUnless(hasattr(os, "mkfifo"), "requires POSIX FIFO")
    def test_fifo_without_writer(self):
        os.mkfifo(self.kernel)
        result = self.probe()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not a regular kernel file", result.stderr)


if __name__ == "__main__":
    unittest.main()
