# SPDX-License-Identifier: GPL-3.0-or-later
import gzip
import hashlib
import os
import platform
import select
import subprocess
import sys
import tempfile
from pathlib import Path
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


    def test_newc_layout_independent_of_archive_writer(self):
        init = smoke.make_init()
        for name, generate in (("normal", smoke.make_initramfs),
                               ("pinned", smoke.make_pinned_profile14_initramfs)):
            with self.subTest(profile=name):
                archive = gzip.decompress(generate(init))
                offset = 0
                expected = (
                    (b"dev", 1, 0o40755, 2, 0, 0, b""),
                    (b"dev/console", 2, 0o20600, 1, 5, 1, b""),
                    (b"init", 3, 0o100755, 1, 0, 0, init),
                    (b"TRAILER!!!", 0, 0, 1, 0, 0, b""),
                )
                for path, ino, mode, links, major, minor, data in expected:
                    header = archive[offset:offset + 110]
                    self.assertEqual(len(header), 110)
                    self.assertEqual(header[:6], b"070701")
                    fields = tuple(int(header[i:i + 8], 16) for i in range(6, 110, 8))
                    self.assertEqual(fields, (ino, mode, 0, 0, links, 0, len(data),
                                              0, 0, major, minor, len(path) + 1, 0))
                    name_end = offset + 110 + fields[11]
                    self.assertEqual(archive[offset + 110:name_end], path + b"\0")
                    data_start = (name_end + 3) & ~3
                    self.assertEqual(archive[name_end:data_start], bytes(data_start - name_end))
                    data_end = data_start + fields[6]
                    self.assertEqual(archive[data_start:data_end], data)
                    offset = (data_end + 3) & ~3
                    self.assertEqual(archive[data_end:offset], bytes(offset - data_end))
                self.assertEqual(offset, len(archive))

    @unittest.skipUnless(sys.platform.startswith("linux") and platform.machine().lower() in
                         ("x86_64", "amd64"), "native Linux x86-64 required")
    def test_generated_init_executes_and_emits_exact_marker(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = Path(directory) / "init"
            executable.write_bytes(smoke.make_init())
            executable.chmod(0o700)
            with subprocess.Popen([str(executable)], stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE) as process:
                try:
                    ready, _, _ = select.select([process.stdout], [], [], 5)
                    self.assertTrue(ready, "generated /init produced no marker within five seconds")
                    self.assertEqual(os.read(process.stdout.fileno(), 64), b"SKRILLEX_INIT_OK\n")
                    self.assertIsNone(process.poll(), "generated /init must remain resident")
                finally:
                    if process.poll() is None:
                        process.kill()
                    process.communicate(timeout=5)


if __name__ == "__main__":
    unittest.main()
