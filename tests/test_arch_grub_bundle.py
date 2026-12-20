# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-only validation of inputs to the Arch guest boot bundle."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import os

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_arch_grub_bundle.py"
SPEC = importlib.util.spec_from_file_location("arch_grub_bundle", SCRIPT)
BUILDER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILDER)


class KernelInputTests(unittest.TestCase):
    def test_nonregular_input_rejected_before_open(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = [root, root / "missing"]
            if hasattr(os, "mkfifo"):
                fifo = root / "kernel.fifo"
                os.mkfifo(fifo)
                paths.append(fifo)
            for path in paths:
                with self.subTest(path=path), patch.object(
                        Path, "open", side_effect=AssertionError("unexpected open")):
                    with self.assertRaisesRegex(ValueError, "regular file"):
                        BUILDER.require_x64_bzimage(path)

    def test_regular_header_and_invalid_header(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "kernel"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            path.write_bytes(header)
            BUILDER.require_x64_bzimage(path)
            header[0x236] = 0
            path.write_bytes(header)
            with self.assertRaisesRegex(ValueError, "bzImage"):
                BUILDER.require_x64_bzimage(path)


if __name__ == "__main__":
    unittest.main()
