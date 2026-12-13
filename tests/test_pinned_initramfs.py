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


    def test_cli_output_aliases_rejected_without_writes(self):
        for pinned in (False, True):
            for kind in ("same", "hardlink", "symlink"):
                with self.subTest(pinned=pinned, kind=kind), tempfile.TemporaryDirectory() as directory:
                    output = Path(directory) / "archive"
                    output.write_bytes(b"keep original")
                    elf = Path(directory) / "init"
                    if kind == "same":
                        elf = output
                    elif kind == "hardlink":
                        elf.hardlink_to(output)
                    else:
                        elf.symlink_to(output)
                    args = [sys.executable, str(smoke.__file__), str(output), "--init-elf", str(elf)]
                    if pinned:
                        args.append("--pinned-profile14")
                    result = subprocess.run(args, capture_output=True)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn(b"must be different files", result.stderr)
                    self.assertEqual(output.read_bytes(), b"keep original")
                    self.assertEqual(elf.read_bytes(), b"keep original")

    def test_cli_distinct_outputs(self):
        for pinned in (False, True):
            with self.subTest(pinned=pinned), tempfile.TemporaryDirectory() as directory:
                output = Path(directory) / "archive"
                elf = Path(directory) / "init"
                args = [sys.executable, str(smoke.__file__), str(output), "--init-elf", str(elf)]
                if pinned:
                    args.append("--pinned-profile14")
                subprocess.run(args, check=True, capture_output=True)
                self.assertEqual(elf.read_bytes(), smoke.make_init())
                self.assertEqual(gzip.decompress(output.read_bytes()), smoke.make_archive(elf.read_bytes()))


if __name__ == "__main__":
    unittest.main()
