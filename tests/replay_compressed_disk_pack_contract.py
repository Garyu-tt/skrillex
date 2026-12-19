#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone packer contract; no guest execution or compiler required."""
import hashlib
import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("packer", Path(__file__).resolve().parents[1] / "tools/linux/pack_compressed_disk.py")
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)


class PackContract(unittest.TestCase):
    def test_invalid_parameters_leave_no_output(self):
        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / "original.raw"
            out = Path(directory) / "packed.skrz"
            original = b"A" * 512
            raw.write_bytes(original)
            for kwargs in ({"level": 0}, {"level": 20}, {"level": True},
                           {"expected": ""}, {"expected": "bad"}, {"expected": "z" * 64}):
                with self.subTest(kwargs=kwargs):
                    try:
                        with self.assertRaises(ValueError):
                            packer.pack(raw, out, **kwargs)
                        self.assertFalse(out.exists())
                        self.assertFalse(Path(str(out) + ".json").exists())
                        self.assertEqual(raw.read_bytes(), original)
                    finally:
                        out.unlink(missing_ok=True)
                        Path(str(out) + ".json").unlink(missing_ok=True)
            receipt = packer.pack(raw, out, expected=hashlib.sha256(original).hexdigest().upper())
            self.assertEqual(receipt["original_sha256"], hashlib.sha256(original).hexdigest())
            self.assertEqual(raw.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
