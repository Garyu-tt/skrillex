#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone packer contract; no guest execution or compiler required."""
import ctypes
import ctypes.util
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

    def test_extreme_levels_decode_incompressible_and_partial_frames(self):
        # Independent reader: use the public Zstd decoder, not packer's wrapper.
        lib = ctypes.CDLL(ctypes.util.find_library("zstd") or "libzstd.so.1")
        lib.ZSTD_decompress.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                        ctypes.c_void_p, ctypes.c_size_t]
        lib.ZSTD_decompress.restype = ctypes.c_size_t
        lib.ZSTD_isError.argtypes = [ctypes.c_size_t]
        lib.ZSTD_isError.restype = ctypes.c_uint
        chunks = (hashlib.shake_256(b"disk fixture").digest(65536),
                  bytes(65536), hashlib.shake_256(b"tail").digest(512))
        original = b"".join(chunks)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw = root / "original.raw"
            raw.write_bytes(original)
            for level in (1, 19):
                with self.subTest(level=level):
                    out = root / f"level-{level}.skrz"
                    receipt = packer.pack(raw, out, level=level,
                                          expected=hashlib.sha256(original).hexdigest())
                    archive = out.read_bytes()
                    cursor = 160 + 3 * 48
                    restored = bytearray()
                    for i, chunk in enumerate(chunks):
                        offset, size, length, digest = struct.unpack_from(
                            "<QII32s", archive, 160 + i * 48)
                        self.assertEqual(length, len(chunk))
                        self.assertEqual(digest, hashlib.sha256(chunk).digest())
                        if i == 1:
                            self.assertEqual((offset, size), (0, 0))
                            restored.extend(bytes(length))
                            continue
                        self.assertEqual(offset, cursor)
                        self.assertGreater(size, 0)
                        self.assertLessEqual(offset + size, len(archive))
                        frame = archive[offset:offset + size]
                        buf = ctypes.create_string_buffer(length)
                        count = lib.ZSTD_decompress(buf, length, frame, len(frame))
                        self.assertFalse(lib.ZSTD_isError(count))
                        self.assertEqual(count, length)
                        restored.extend(buf.raw)
                        cursor += size
                    self.assertEqual(cursor, len(archive))
                    self.assertEqual(restored, original)
                    self.assertEqual(receipt["sha256"], hashlib.sha256(archive).hexdigest())
                    self.assertEqual(raw.read_bytes(), original)

    def test_sector_and_exact_chunk_boundaries(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for number, chunks in enumerate(((b"A" * 512,),
                                              (bytes(65536), b"B" * 65536))):
                with self.subTest(lengths=tuple(map(len, chunks))):
                    raw = root / f"original-{number}.raw"
                    out = root / f"packed-{number}.skrz"
                    original = b"".join(chunks)
                    raw.write_bytes(original)
                    receipt = packer.pack(raw, out)
                    archive = out.read_bytes()
                    start = 160 + 48 * len(chunks)
                    header = struct.unpack_from("<8sIIIIQQQQQ32s32s", archive)
                    self.assertEqual(header[:10], (b"SKRZBLK1", 1, 160, 65536, 0,
                        len(original), len(chunks), 48 * len(chunks), start, len(archive)))
                    self.assertEqual(header[10], hashlib.sha256(original).digest())
                    self.assertEqual(header[11], hashlib.sha256(archive[160:start]).digest())
                    cursor = start
                    for i, chunk in enumerate(chunks):
                        offset, size, length, digest = struct.unpack_from(
                            "<QII32s", archive, 160 + i * 48)
                        self.assertEqual((length, digest),
                                         (len(chunk), hashlib.sha256(chunk).digest()))
                        if not any(chunk):
                            self.assertEqual((offset, size), (0, 0))
                        else:
                            self.assertEqual(offset, cursor)
                            self.assertGreater(size, 0)
                            cursor += size
                    self.assertEqual(cursor, len(archive))
                    self.assertEqual(receipt["sha256"], hashlib.sha256(archive).hexdigest())
                    self.assertEqual(raw.read_bytes(), original)

    def test_invalid_source_geometry_refuses_before_publication_and_allows_retry(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw = root / "original.raw"
            out = root / "packed.skrz"
            record = Path(str(out) + ".json")
            for size in (0, 1, 511, 513, 65535, 65537):
                with self.subTest(size=size):
                    original = b"A" * size
                    raw.write_bytes(original)
                    with self.assertRaisesRegex(ValueError, "whole sectors"):
                        packer.pack(raw, out)
                    self.assertFalse(out.exists())
                    self.assertFalse(record.exists())
                    self.assertEqual(raw.read_bytes(), original)
            original = b"B" * 512
            raw.write_bytes(original)
            receipt = packer.pack(raw, out)
            self.assertEqual(receipt["original_sha256"], hashlib.sha256(original).hexdigest())
            self.assertEqual(receipt["sha256"], hashlib.sha256(out.read_bytes()).hexdigest())
            self.assertTrue(record.is_file())
            self.assertEqual(raw.read_bytes(), original)

    def test_valid_but_wrong_source_pin_cannot_certify_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            raw, out = root / "original.raw", root / "wrong.skrz"
            original = b"A" * 512
            raw.write_bytes(original)
            wrong = hashlib.sha256(b"B" * 512).hexdigest()
            with self.assertRaisesRegex(ValueError, "does not match the pinned image"):
                packer.pack(raw, out, expected=wrong)
            self.assertFalse(Path(str(out) + ".json").exists())
            # A failed attempt may leave an unsealed archive. Never treat it
            # as a receipt-backed artifact or silently overwrite it.
            if out.exists():
                failed_bytes = out.read_bytes()
                self.assertNotEqual(failed_bytes[:8], b"SKRZBLK1")
                with self.assertRaises(FileExistsError):
                    packer.pack(raw, out, expected=hashlib.sha256(original).hexdigest())
                self.assertEqual(out.read_bytes(), failed_bytes)
            self.assertEqual(raw.read_bytes(), original)
            fresh = root / "verified.skrz"
            receipt = packer.pack(raw, fresh, expected=hashlib.sha256(original).hexdigest())
            self.assertEqual(receipt["original_sha256"], hashlib.sha256(original).hexdigest())
            self.assertEqual(receipt["sha256"], hashlib.sha256(fresh.read_bytes()).hexdigest())
            self.assertTrue(Path(str(fresh) + ".json").is_file())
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
