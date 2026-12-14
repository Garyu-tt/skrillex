# SPDX-License-Identifier: GPL-3.0-or-later
import gzip
import hashlib
import io
from contextlib import redirect_stderr
from pathlib import Path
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

    def test_same_file_is_refused_before_writing(self):
        for options in ([], ["--pinned-profile14"]):
            with self.subTest(options=options):
                args = ["make_smoke_initramfs", "archive", "--init-elf", "elf"] + options
                with patch("sys.argv", args), patch.object(Path, "samefile", return_value=True), \
                     patch.object(Path, "write_bytes") as write, redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit) as raised:
                        smoke.main()
                    self.assertEqual(raised.exception.code, 2)
                    write.assert_not_called()

    def test_distinct_new_outputs_keep_pinned_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            archive, elf = base / "archive", base / "elf"
            args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf), "--pinned-profile14"]
            with patch("sys.argv", args):
                smoke.main()
            self.assertEqual(elf.read_bytes(), smoke.make_init())
            self.assertEqual(archive.read_bytes(), smoke.make_pinned_profile14_initramfs(smoke.make_init()))


if __name__ == "__main__":
    unittest.main()
