# SPDX-License-Identifier: GPL-3.0-or-later
"""Check smoke archive layout and prevent output alias corruption."""
import gzip
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / "tools/linux/make_smoke_initramfs.py"


class SmokeInitramfsTests(unittest.TestCase):
    def run_tool(self, archive, elf):
        return subprocess.run([sys.executable, str(TOOL), str(archive),
                               "--init-elf", str(elf)], capture_output=True)

    def test_hardlink_outputs_are_rejected_without_mutation(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive, elf = Path(tmp) / "archive.gz", Path(tmp) / "init"
            archive.write_bytes(b"previous artifact")
            try:
                os.link(archive, elf)
            except OSError as error:
                self.skipTest(f"hard links unavailable: {error}")
            result = self.run_tool(archive, elf)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(archive.read_bytes(), b"previous artifact")
            self.assertEqual(elf.read_bytes(), b"previous artifact")

    def test_same_path_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "existing"
            archive.write_bytes(b"previous artifact")
            self.assertNotEqual(self.run_tool(archive, archive).returncode, 0)
            self.assertEqual(archive.read_bytes(), b"previous artifact")

    def test_invalid_second_output_preserves_existing_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "archive.gz"
            directory = root / "directory"
            directory.mkdir()
            for elf in (directory, root / "missing" / "init"):
                with self.subTest(elf=elf):
                    archive.write_bytes(b"previous artifact")
                    result = self.run_tool(archive, elf)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(archive.read_bytes(), b"previous artifact")

    def test_nontraversable_parent_preserves_existing_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "archive.gz"
            not_directory = root / "ordinary-file"
            not_directory.write_bytes(b"not a directory")
            for component in (root / "missing", not_directory):
                with self.subTest(component=component):
                    archive.write_bytes(b"previous artifact")
                    elf = component / ".." / "init"
                    self.assertFalse(elf.parent.is_dir())
                    self.assertNotEqual(self.run_tool(archive, elf).returncode, 0)
                    self.assertEqual(archive.read_bytes(), b"previous artifact")
                    self.assertFalse((root / "init").exists())

    def test_deterministic_archive_contains_exact_elf(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive, elf = Path(tmp) / "archive.gz", Path(tmp) / "init"
            result = self.run_tool(archive, elf)
            self.assertEqual(result.returncode, 0, result.stderr)
            first = archive.read_bytes()
            self.assertEqual(self.run_tool(archive, elf).returncode, 0)
            self.assertEqual(archive.read_bytes(), first)
            data = gzip.decompress(first)
            entries = {}
            pos = 0
            while pos < len(data):
                self.assertEqual(data[pos:pos + 6], b"070701")
                fields = [int(data[pos + 6 + i*8:pos + 14 + i*8], 16)
                          for i in range(13)]
                pos += 110
                name = data[pos:pos + fields[11] - 1].decode("ascii")
                pos = (pos + fields[11] + 3) & ~3
                entries[name] = (fields, data[pos:pos + fields[6]])
                pos = (pos + fields[6] + 3) & ~3
            self.assertEqual(list(entries), ["dev", "dev/console", "init", "TRAILER!!!"])
            self.assertEqual(entries["dev/console"][0][9:11], [5, 1])
            self.assertEqual(entries["init"][0][1], 0o100755)
            self.assertEqual(entries["init"][1], elf.read_bytes())
            self.assertEqual(struct.unpack_from("<H", elf.read_bytes(), 18)[0], 62)
            self.assertTrue(elf.read_bytes().endswith(b"SKRILLEX_INIT_OK\n"))


if __name__ == "__main__":
    unittest.main()
