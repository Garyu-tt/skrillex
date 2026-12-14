# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from tools.isa.spirv_decode import read_regular_input


class SpirvReadOwnershipTests(unittest.TestCase):
    def test_descriptor_closed_on_every_post_open_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.bin"
            path.write_bytes(b"abcdef")
            original_open, original_fstat = os.open, os.fstat
            for stage in ("fstat", "fdopen", "read"):
                with self.subTest(stage=stage):
                    opened = []
                    failure = OSError("injected " + stage)

                    def track_open(*args, **kwargs):
                        fd = original_open(*args, **kwargs)
                        opened.append(fd)
                        return fd

                    stream = MagicMock()
                    stream.__enter__.return_value.read.side_effect = failure
                    with patch("tools.isa.spirv_decode.os.open", side_effect=track_open), \
                         patch("tools.isa.spirv_decode.os.fstat", side_effect=(
                             failure if stage == "fstat" else original_fstat)), \
                         patch("tools.isa.spirv_decode.os.fdopen", side_effect=(
                             failure if stage == "fdopen" else None), return_value=stream):
                        with self.assertRaises(OSError) as caught:
                            read_regular_input(path, 3)
                        self.assertIs(caught.exception, failure)
                        self.assertEqual(len(opened), 1)
                        with self.assertRaises(OSError):
                            original_fstat(opened[0])
                    self.assertEqual(read_regular_input(path, 3), b"abcd")
                    self.assertEqual(read_regular_input(path, 6), b"abcdef")
                    self.assertEqual(read_regular_input(path, 7), b"abcdef")

    def test_success_closes_descriptor_and_preserves_one_byte_probe(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.bin"
            path.write_bytes(b"abcdef")
            original_open, original_fstat = os.open, os.fstat
            for limit in (0, 5, 6, 7):
                with self.subTest(limit=limit):
                    opened = []

                    def track_open(*args, **kwargs):
                        fd = original_open(*args, **kwargs)
                        opened.append(fd)
                        return fd

                    with patch("tools.isa.spirv_decode.os.open", side_effect=track_open):
                        self.assertEqual(read_regular_input(path, limit), b"abcdef"[:limit + 1])
                        self.assertEqual(len(opened), 1)
                        with self.assertRaises(OSError):
                            original_fstat(opened[0])
