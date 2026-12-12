# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real initramfs CLI, including existing file aliases."""
import gzip
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_smoke_initramfs.py"


class SmokeInitramfsTest(unittest.TestCase):
    def invoke(self, archive, elf):
        return subprocess.run([sys.executable, str(SCRIPT), str(archive),
                               "--init-elf", str(elf)], capture_output=True)

    def test_existing_aliases_preserve_original(self):
        for kind in ("same", "hardlink", "symlink"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as temp:
                archive = Path(temp) / "archive"
                archive.write_bytes(b"keep me")
                elf = Path(temp) / "elf"
                if kind == "same":
                    elf = archive
                else:
                    try:
                        if kind == "hardlink":
                            os.link(archive, elf)
                        else:
                            elf.symlink_to(archive)
                    except (OSError, NotImplementedError) as exc:
                        self.skipTest(f"{kind} unsupported: {exc}")
                result = self.invoke(archive, elf)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(b"must be different files", result.stderr)
                self.assertEqual(archive.read_bytes(), b"keep me")
                self.assertEqual(elf.read_bytes(), b"keep me")

    def test_distinct_outputs(self):
        for existing in (False, True):
            with self.subTest(existing=existing), tempfile.TemporaryDirectory() as temp:
                archive, elf = Path(temp) / "archive", Path(temp) / "elf"
                if existing:
                    archive.write_bytes(b"old archive")
                    elf.write_bytes(b"old elf")
                result = self.invoke(archive, elf)
                self.assertEqual(result.returncode, 0, result.stderr)
                image = elf.read_bytes()
                self.assertTrue(image.startswith(b"\x7fELF"))
                self.assertIn(image, gzip.decompress(archive.read_bytes()))


if __name__ == "__main__":
    unittest.main()
