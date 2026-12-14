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

    def test_hardlinked_outputs_refused_without_writes(self):
        for options in ([], ["--pinned-profile14"]):
            with self.subTest(options=options), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "archive.gz"
                elf = Path(directory) / "init.elf"
                archive.write_bytes(b"original")
                try:
                    elf.hardlink_to(archive)
                except (OSError, NotImplementedError) as error:
                    self.skipTest(f"hard links unavailable: {error}")
                result = subprocess.run([sys.executable, smoke.__file__, str(archive),
                                         "--init-elf", str(elf), *options],
                                        capture_output=True, check=False)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(b"must be different files", result.stderr)
                self.assertEqual(archive.read_bytes(), b"original")
                self.assertEqual(elf.read_bytes(), b"original")
                self.assertTrue(archive.samefile(elf))

    def test_distinct_outputs_remain_supported(self):
        for options in ([], ["--pinned-profile14"]):
            with self.subTest(options=options), tempfile.TemporaryDirectory() as directory:
                archive = Path(directory) / "archive.gz"
                elf = Path(directory) / "init.elf"
                result = subprocess.run([sys.executable, smoke.__file__, str(archive),
                                         "--init-elf", str(elf), *options],
                                        capture_output=True, check=False)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(elf.read_bytes(), smoke.make_init())
                self.assertEqual(gzip.decompress(archive.read_bytes()),
                                 smoke.make_archive(elf.read_bytes()))
                if options:
                    self.assertEqual(hashlib.sha256(archive.read_bytes()).hexdigest(),
                                     smoke.PINNED_PROFILE14_SHA256)

    def test_normal_generator_unchanged(self):
        init = smoke.make_init()
        self.assertEqual(gzip.decompress(smoke.make_initramfs(init)),
                         smoke.make_archive(init))


if __name__ == "__main__":
    unittest.main()
