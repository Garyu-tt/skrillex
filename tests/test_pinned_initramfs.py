# SPDX-License-Identifier: GPL-3.0-or-later
import gzip
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.linux import make_smoke_initramfs as smoke


class PinnedInitramfsTests(unittest.TestCase):
    def test_exact_stream(self):
        init = smoke.make_init()
        data = smoke.make_pinned_profile14_initramfs(init)
        self.assertEqual(len(data), 209)
        self.assertEqual(hashlib.sha256(data).hexdigest(),
                         "1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40")
        self.assertEqual(gzip.decompress(data), smoke.make_archive(init))

    def test_changed_source_rejected(self):
        with self.assertRaises(ValueError):
            smoke.make_pinned_profile14_initramfs(smoke.make_init() + b"x")

    def test_corrupted_fixture_rejected(self):
        with patch.object(smoke, "_PINNED_PROFILE14", "AAAA"):
            with self.assertRaises(ValueError):
                smoke.make_pinned_profile14_initramfs(smoke.make_init())

    def test_normal_generator_unchanged(self):
        init = smoke.make_init()
        self.assertEqual(gzip.decompress(smoke.make_initramfs(init)),
                         smoke.make_archive(init))

    def test_cli_refuses_output_aliases_before_writing(self):
        for pinned in (False, True):
            for alias in ("same", "hardlink", "symlink"):
                with self.subTest(pinned=pinned, alias=alias), tempfile.TemporaryDirectory() as tmp:
                    output = Path(tmp) / "archive"
                    output.write_bytes(b"existing evidence")
                    elf = output if alias == "same" else Path(tmp) / "init"
                    if alias == "hardlink":
                        elf.hardlink_to(output)
                    elif alias == "symlink":
                        elf.symlink_to(output)
                    command = [sys.executable, str(Path(smoke.__file__)), str(output),
                               "--init-elf", str(elf)]
                    if pinned:
                        command.append("--pinned-profile14")
                    result = subprocess.run(command, capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn(b"must be different files", result.stderr)
                    self.assertEqual(output.read_bytes(), b"existing evidence")
                    self.assertEqual(elf.read_bytes(), b"existing evidence")
                    self.assertTrue(output.samefile(elf))

    def test_cli_writes_distinct_outputs(self):
        for pinned in (False, True):
            for existing in (False, True):
                with self.subTest(pinned=pinned, existing=existing), tempfile.TemporaryDirectory() as tmp:
                    output, elf = Path(tmp) / "archive", Path(tmp) / "init"
                    if existing:
                        output.write_bytes(b"old archive")
                        elf.write_bytes(b"old elf")
                    command = [sys.executable, str(Path(smoke.__file__)), str(output),
                               "--init-elf", str(elf)]
                    if pinned:
                        command.append("--pinned-profile14")
                    result = subprocess.run(command, capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    init = smoke.make_init()
                    self.assertEqual(elf.read_bytes(), init)
                    self.assertEqual(gzip.decompress(output.read_bytes()), smoke.make_archive(init))
                    if pinned:
                        self.assertEqual(hashlib.sha256(output.read_bytes()).hexdigest(),
                                         smoke.PINNED_PROFILE14_SHA256)


if __name__ == "__main__":
    unittest.main()
