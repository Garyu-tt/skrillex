#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline regression for output aliases; no guest execution."""
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_smoke_initramfs.py"


class OutputTests(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, SCRIPT, *args], capture_output=True, timeout=10)

    def test_aliases_preserve_existing_bytes(self):
        for kind in ("same", "hardlink", "symlink"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as temp:
                archive = Path(temp) / "initramfs.gz"
                elf = Path(temp) / "init.elf"
                archive.write_bytes(b"sentinel")
                if kind == "same":
                    elf = archive
                elif kind == "hardlink":
                    os.link(archive, elf)
                else:
                    elf.symlink_to(archive)
                result = self.run_cli(archive, "--init-elf", elf)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(b"must be different files", result.stderr)
                self.assertEqual(archive.read_bytes(), b"sentinel")
                self.assertEqual(elf.read_bytes(), b"sentinel")

    def test_distinct_paths(self):
        for existing in ("neither", "archive", "elf", "both", "archive-only"):
            with self.subTest(existing=existing), tempfile.TemporaryDirectory() as temp:
                archive = Path(temp) / "initramfs.gz"
                elf = Path(temp) / "init.elf"
                if existing in ("archive", "both"):
                    archive.write_bytes(b"old archive")
                if existing in ("elf", "both"):
                    elf.write_bytes(b"old ELF")
                args = [archive] if existing == "archive-only" else [archive, "--init-elf", elf]
                result = self.run_cli(*args)
                self.assertEqual(result.returncode, 0, result.stderr)
                raw = gzip.decompress(archive.read_bytes())
                self.assertTrue(raw.startswith(b"070701"))
                if existing != "archive-only":
                    self.assertTrue(elf.read_bytes().startswith(b"\x7fELF"))
                    self.assertIn(elf.read_bytes(), raw)
                else:
                    self.assertFalse(elf.exists())


if __name__ == "__main__":
    unittest.main()
