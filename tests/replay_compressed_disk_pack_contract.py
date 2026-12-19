#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone packer contract; no guest execution or compiler required."""
import hashlib
import importlib.util
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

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


    def test_existing_receipt_refuses_before_creating_archive(self):
        for kind in ("file", "dangling_symlink", "directory", "fifo"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as directory:
                raw = Path(directory) / "original.raw"
                out = Path(directory) / "packed.skrz"
                side = Path(str(out) + ".json")
                raw.write_bytes(b"A" * 512)
                if kind == "file":
                    side.write_bytes(b"old receipt")
                elif kind == "dangling_symlink":
                    side.symlink_to(Path(directory) / "missing")
                elif kind == "directory":
                    side.mkdir()
                else:
                    os.mkfifo(side)
                before = side.lstat()
                with self.assertRaises(FileExistsError):
                    packer.pack(raw, out)
                self.assertFalse(out.exists())
                self.assertEqual(side.lstat().st_ino, before.st_ino)
                self.assertEqual(raw.read_bytes(), b"A" * 512)
                if kind == "file":
                    self.assertEqual(side.read_bytes(), b"old receipt")

    def test_output_replacement_after_sync_is_not_certified(self):
        for replacement in ("file", "symlink", "in_place"):
            with self.subTest(replacement=replacement), tempfile.TemporaryDirectory() as directory:
                raw = Path(directory) / "original.raw"
                out = Path(directory) / "packed.skrz"
                displaced = Path(directory) / "displaced.skrz"
                other = Path(directory) / "other"
                raw.write_bytes(b"A" * 512)
                other.write_bytes(b"not the packed image")
                real_sync = packer.os.fsync

                def replace_after_sync(fd):
                    real_sync(fd)
                    if replacement == "in_place":
                        with out.open("r+b") as damaged:
                            damaged.write(b"CORRUPT!")
                        return
                    out.rename(displaced)
                    if replacement == "file":
                        out.write_bytes(other.read_bytes())
                    else:
                        out.symlink_to(other)

                with patch.object(packer.os, "fsync", side_effect=replace_after_sync):
                    with self.assertRaisesRegex(ValueError, "output identity"):
                        packer.pack(raw, out)
                self.assertFalse(Path(str(out) + ".json").exists())
                self.assertEqual(other.read_bytes(), b"not the packed image")
                self.assertEqual(raw.read_bytes(), b"A" * 512)

    def test_receipt_hash_and_length_match_actual_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / "original.raw"
            out = Path(directory) / "packed.skrz"
            raw.write_bytes(bytes(65536) + b"B" * 512)
            receipt = packer.pack(raw, out)
            self.assertEqual(receipt["bytes"], out.stat().st_size)
            self.assertEqual(receipt["sha256"], hashlib.sha256(out.read_bytes()).hexdigest())


    def test_source_replacement_after_output_sync_is_not_certified(self):
        for replacement in ("file", "symlink", "in_place"):
            with self.subTest(replacement=replacement), tempfile.TemporaryDirectory() as directory:
                raw = Path(directory) / "original.raw"
                out = Path(directory) / "packed.skrz"
                displaced = Path(directory) / "displaced.raw"
                other = Path(directory) / "other"
                raw.write_bytes(b"A" * 512)
                other.write_bytes(b"B" * 512)
                real_sync = packer.os.fsync

                def replace_after_sync(fd):
                    real_sync(fd)
                    if replacement == "in_place":
                        raw.write_bytes(b"B" * 512)
                        return
                    raw.rename(displaced)
                    if replacement == "file":
                        raw.write_bytes(other.read_bytes())
                    else:
                        raw.symlink_to(other)

                with patch.object(packer.os, "fsync", side_effect=replace_after_sync):
                    with self.assertRaisesRegex(ValueError, "original identity"):
                        packer.pack(raw, out)
                self.assertFalse(Path(str(out) + ".json").exists())
                self.assertEqual(other.read_bytes(), b"B" * 512)
                if replacement != "in_place":
                    self.assertEqual(displaced.read_bytes(), b"A" * 512)


if __name__ == "__main__":
    unittest.main()
