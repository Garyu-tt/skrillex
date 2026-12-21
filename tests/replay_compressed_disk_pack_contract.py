#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone packer contract; no guest execution or compiler required."""
import hashlib
import importlib.util
from pathlib import Path
import tempfile
import struct
import unittest

spec = importlib.util.spec_from_file_location("packer", Path(__file__).resolve().parents[1] / "tools/linux/pack_compressed_disk.py")
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)


class PackContract(unittest.TestCase):
    def test_repeat_packing_produces_identical_archive_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw = root / "original.raw"
            data = b"A" * 512 + bytes(512)
            raw.write_bytes(data)
            first, second = root / "first.skrz", root / "second.skrz"
            a = packer.pack(raw, first)
            b = packer.pack(raw, second)
            self.assertEqual(first.read_bytes(), second.read_bytes())
            self.assertEqual(a["sha256"], b["sha256"])
            self.assertEqual(a["original_sha256"], hashlib.sha256(data).hexdigest())
            self.assertEqual(raw.read_bytes(), data)

    def test_index_layout_for_sparse_and_partial_chunks(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw, out = root / "original.raw", root / "packed.skrz"
            chunks = (b"A" * 65536, bytes(65536), b"B" * 512)
            original = b"".join(chunks)
            raw.write_bytes(original)
            receipt = packer.pack(raw, out)
            archive = out.read_bytes()
            header = struct.unpack_from("<8sIIIIQQQQQ32s32s", archive)
            self.assertEqual(header[:10], (b"SKRZBLK1", 1, 160, 65536, 0,
                len(original), 3, 144, 304, len(archive)))
            self.assertEqual(header[10], hashlib.sha256(original).digest())
            index = archive[160:304]
            self.assertEqual(header[11], hashlib.sha256(index).digest())
            self.assertEqual(archive[128:160], hashlib.sha256(archive[:128]).digest())
            entries = [struct.unpack_from("<QII32s", index, i * 48) for i in range(3)]
            self.assertEqual([e[2] for e in entries], [65536, 65536, 512])
            self.assertEqual([e[3] for e in entries],
                             [hashlib.sha256(chunk).digest() for chunk in chunks])
            self.assertEqual(entries[1][:2], (0, 0))
            self.assertEqual(entries[0][0], 304)
            self.assertGreater(entries[0][1], 0)
            self.assertGreater(entries[2][1], 0)
            self.assertEqual(entries[2][0], entries[0][0] + entries[0][1])
            self.assertEqual(len(archive), entries[2][0] + entries[2][1])
            self.assertEqual(receipt["sha256"], hashlib.sha256(archive).hexdigest())
            self.assertEqual(raw.read_bytes(), original)

    def test_all_zero_partial_final_chunk_has_no_payload(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw, out = root / "original.raw", root / "packed.skrz"
            original = bytes(65536 + 512)
            raw.write_bytes(original)
            receipt = packer.pack(raw, out)
            archive = out.read_bytes()
            header = struct.unpack_from("<8sIIIIQQQQQ32s32s", archive)
            self.assertEqual(header[:10], (b"SKRZBLK1", 1, 160, 65536, 0,
                len(original), 2, 96, 256, 256))
            self.assertEqual(len(archive), 256)
            self.assertEqual(header[10], hashlib.sha256(original).digest())
            self.assertEqual(header[11], hashlib.sha256(archive[160:]).digest())
            self.assertEqual(archive[128:160], hashlib.sha256(archive[:128]).digest())
            for i, size in enumerate((65536, 512)):
                self.assertEqual(struct.unpack_from("<QII32s", archive, 160 + i * 48),
                                 (0, 0, size, hashlib.sha256(bytes(size)).digest()))
            self.assertEqual(receipt["sha256"], hashlib.sha256(archive).hexdigest())
            self.assertEqual(raw.read_bytes(), original)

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
