# SPDX-License-Identifier: GPL-3.0-or-later
import errno
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools.isa.spirv_decode import read_regular_input


class SpirvCliIoTests(unittest.TestCase):
    def test_bounded_read_and_overflow_probe(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.bin"
            for size in (0, 7, 8, 9, 4096):
                with self.subTest(size=size):
                    data = bytes(range(256)) * 16
                    data = data[:size]
                    path.write_bytes(data)
                    self.assertEqual(read_regular_input(path, 8), data[:9])
                    self.assertEqual(path.read_bytes(), data)

    def test_descriptor_closed_on_success_and_io_errors(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.bin"
            path.write_bytes(b"abc")
            original_open = os.open
            for failure in (None, "fstat", "fdopen"):
                with self.subTest(failure=failure):
                    opened = []

                    def capture(*args, **kwargs):
                        fd = original_open(*args, **kwargs)
                        opened.append(fd)
                        return fd

                    with patch("tools.isa.spirv_decode.os.open", side_effect=capture):
                        if failure is None:
                            self.assertEqual(read_regular_input(path, 8), b"abc")
                        else:
                            error = OSError(errno.EIO, "injected I/O error")
                            with patch(f"tools.isa.spirv_decode.os.{failure}", side_effect=error):
                                with self.assertRaises(OSError) as raised:
                                    read_regular_input(path, 8)
                            self.assertIs(raised.exception, error)
                    self.assertEqual(len(opened), 1)
                    try:
                        with self.assertRaises(OSError) as closed:
                            os.fstat(opened[0])
                        self.assertEqual(closed.exception.errno, errno.EBADF)
                    finally:
                        # Clean up even if a regression leaves the descriptor open.
                        try:
                            os.close(opened[0])
                        except OSError as error:
                            if error.errno != errno.EBADF:
                                raise
                    self.assertEqual(read_regular_input(path, 8), b"abc")
