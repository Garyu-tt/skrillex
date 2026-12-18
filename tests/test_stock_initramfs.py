#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Controls for preserved CPIO contents and refused damaged/ambiguous inputs."""
import gzip
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

PATH = Path(__file__).resolve().parents[1] / "tools/linux/prepare_stock_initramfs.py"
SPEC = importlib.util.spec_from_file_location("stock_initramfs", PATH)
TOOL = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOL)


def record(name, data=b"", *, ino=1, mode=stat.S_IFREG | 0o644,
           links=1, crc=False, uid=123, gid=456, mtime=9876):
    # Independent newc fixture writer: fields in the documented on-wire order.
    name = name.encode() + b"\0"
    values = (ino, mode, uid, gid, links, mtime, len(data), 8, 1, 0, 0,
              len(name), sum(data) & 0xFFFFFFFF if crc else 0)
    blob = (b"070702" if crc else b"070701") + b"".join(f"{v:08x}".encode() for v in values) + name
    blob += b"\0" * (-len(blob) % 4)
    blob += data
    return blob + b"\0" * (-len(blob) % 4)


TRAILER = record("TRAILER!!!", ino=0, mode=0)


def packed(raw):
    return gzip.compress(raw, mtime=0)


class ExpansionTests(unittest.TestCase):
    def setUp(self):
        # Two hard links, a symlink, executable file and non-default metadata.
        self.early = record("kernel", mode=stat.S_IFDIR | 0o755) + TRAILER
        self.main = (record("first", ino=17, links=2) +
                     record("second", b"same inode contents", ino=17, links=2) +
                     record("link", b"second", mode=stat.S_IFLNK | 0o777) +
                     record("init", b"\x7fELF\0unaltered", mode=stat.S_IFREG | 0o755, crc=True) + TRAILER)

    def test_exact_single_and_mixed_archives(self):
        for source, expected in ((packed(self.main), self.main),
                                 (self.early + b"\0" * 16 + packed(self.main), self.early + b"\0" * 16 + self.main),
                                 (self.early + self.main, self.early + self.main)):
            with self.subTest(source_size=len(source)):
                result, receipt = TOOL.expand_bytes(source, len(expected))
                self.assertEqual(result, expected)
                self.assertEqual(receipt["output_sha256"], hashlib.sha256(expected).hexdigest())
                self.assertTrue(receipt["all_cpio_archive_bytes_and_order_preserved"])

    def test_concatenated_gzip_and_trailer_boundaries(self):
        # Identical inode keys across a trailer remain separate archives.
        other = record("elsewhere", b"other bytes", ino=17, links=2) + TRAILER
        result, receipt = TOOL.expand_bytes(packed(self.main) + packed(other))
        self.assertEqual(result, self.main + other)
        self.assertEqual(receipt["gzip_members"], 2)
        self.assertEqual(len(receipt["cpio_archives"]), 2)

    def test_padding_is_added_only_between_archive_spans(self):
        source = b"\0" + packed(self.main) + b"\0" * 3 + packed(self.early)
        expected = b"\0" * 4 + self.main + b"\0" * 4 + self.early
        result, receipt = TOOL.expand_bytes(source)
        self.assertEqual(result, expected)
        self.assertEqual(receipt["inserted_inter_archive_zero_bytes"], 4)

    def test_bad_gzip_crc_length_truncation_and_trailing_data(self):
        valid = packed(self.main)
        crc = bytearray(valid); crc[-8] ^= 0x80
        length = bytearray(valid); length[-4] ^= 1
        for bad in (bytes(crc), bytes(length), valid[:-1], valid[:13], valid + b"junk",
                    valid + b"\xfd7zXZ", valid + packed(b"not a CPIO archive")):
            with self.subTest(prefix=bad[:8], size=len(bad)):
                with self.assertRaises(TOOL.FormatError):
                    TOOL.expand_bytes(bad)

    def test_cpio_metadata_and_extent_validation(self):
        bad_crc = bytearray(record("file", b"abc", crc=True) + TRAILER)
        bad_crc[bad_crc.find(b"abc")] ^= 1
        bad_name = bytearray(self.main); bad_name[115] = 65
        bad_hex = bytearray(self.main); bad_hex[20] = ord("q")
        bad_checksum = bytearray(self.main); bad_checksum[109] = ord("1")
        for bad in (bytes(bad_crc), bytes(bad_name), bytes(bad_hex), bytes(bad_checksum),
                    record("file", b"abc"), record("TRAILER!!!", b"x"),
                    record("device", b"x", mode=stat.S_IFCHR | 0o600) + TRAILER,
                    b"\0" + self.main, self.main[:111]):
            with self.subTest(prefix=bad[:16], size=len(bad)):
                with self.assertRaises(TOOL.FormatError):
                    TOOL.expand_bytes(packed(bad))

    def test_exact_cap_and_decompression_bomb_bound(self):
        source = packed(self.main)
        self.assertEqual(TOOL.expand_bytes(source, len(self.main))[0], self.main)
        with self.assertRaises(TOOL.FormatError):
            TOOL.expand_bytes(source, len(self.main) - 1)
        large = record("zeros", b"\0" * (2 * 1024 * 1024)) + TRAILER
        with self.assertRaises(TOOL.FormatError):
            TOOL.expand_bytes(packed(large), 4096)
        for limit in (0, -1, TOOL.MAX_BYTES + 1):
            with self.assertRaises(TOOL.FormatError):
                TOOL.expand_bytes(source, limit)

    def test_immutable_source_and_exclusive_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "prepared"
            original = self.early + packed(self.main)
            source.write_bytes(original)
            before = TOOL.identity(source.stat())
            pin = hashlib.sha256(original).hexdigest()
            report = TOOL.prepare(source, out, pin, len(original), len(self.early + self.main))
            self.assertEqual(TOOL.identity(source.stat()), before)
            self.assertEqual(source.read_bytes(), original)
            self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.early + self.main)
            self.assertEqual(json.loads((out / "manifest.json").read_text()), report)
            with self.assertRaises(FileExistsError):
                TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.early + self.main)
            for name, bad_pin, limit in (("wrong-pin", "0" * 64, len(original)),
                                         ("short-limit", pin, len(original) - 1)):
                with self.assertRaises(TOOL.FormatError):
                    TOOL.prepare(source, base / name, bad_pin, limit, TOOL.DEFAULT_BYTES)
                self.assertFalse((base / name).exists())

    def test_source_mutation_between_hash_passes_is_refused_before_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            original = packed(self.main)
            pin = hashlib.sha256(original).hexdigest()
            real_expand = TOOL.expand_bytes
            for fault in ("same-size", "grow"):
                with self.subTest(fault=fault):
                    source = base / (fault + ".img")
                    source.write_bytes(original)
                    out = base / (fault + "-out")

                    def change_after_validation(data, limit):
                        self.assertEqual(data, original)
                        result = real_expand(data, limit)
                        with source.open("r+b") as stream:
                            if fault == "same-size":
                                stream.write(bytes([original[0] ^ 1]))
                            else:
                                stream.seek(0, os.SEEK_END)
                                stream.write(b"X")
                        return result

                    with mock.patch.object(TOOL, "expand_bytes", change_after_validation):
                        with self.assertRaisesRegex(TOOL.FormatError, "input (identity/content changed|grew)"):
                            TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                    self.assertFalse(out.exists())
                    self.assertNotEqual(source.read_bytes(), original)
                    source.write_bytes(original)
                    report = TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                    self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)
                    self.assertEqual(json.loads((out / "manifest.json").read_text()), report)

    def test_failed_manifest_publication_leaves_no_final_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "stock.img"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_fsync = os.fsync

            def partial_dump(report, stream, **kwargs):
                stream.write('{"saved_output_verified": true,')
                raise OSError("injected manifest write failure")

            for fault in ("write", "fsync"):
                with self.subTest(fault=fault):
                    out = base / fault
                    calls = 0

                    def fail_second_fsync(fd):
                        nonlocal calls
                        calls += 1
                        if calls == 2:
                            raise OSError("injected manifest fsync failure")
                        return real_fsync(fd)

                    patch = (mock.patch.object(TOOL.json, "dump", partial_dump)
                             if fault == "write" else
                             mock.patch.object(TOOL.os, "fsync", fail_second_fsync))
                    with patch, self.assertRaisesRegex(OSError, "injected manifest"):
                        TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                    self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)
                    self.assertEqual(sorted(p.name for p in out.iterdir()),
                                     ["initrd.expanded.cpio"])
                    self.assertEqual(source.read_bytes(), original)

    def test_manifest_rename_failure_is_recoverable_in_fresh_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "stock.img"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            failed = base / "failed"
            real_rename = os.rename
            observed = []

            def refuse_publish(pending, final):
                self.assertEqual(Path(final), failed / "manifest.json")
                self.assertFalse(Path(final).exists())
                receipt = json.loads(Path(pending).read_text())
                self.assertTrue(receipt["saved_output_verified"])
                self.assertEqual(receipt["output_sha256"],
                                 hashlib.sha256(self.main).hexdigest())
                observed.append(receipt)
                raise OSError("injected rename failure")

            with mock.patch.object(TOOL.os, "rename", refuse_publish):
                with self.assertRaisesRegex(OSError, "injected rename failure"):
                    TOOL.prepare(source, failed, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(len(observed), 1)
            self.assertEqual(sorted(p.name for p in failed.iterdir()),
                             ["initrd.expanded.cpio"])
            self.assertEqual((failed / "initrd.expanded.cpio").read_bytes(), self.main)
            with self.assertRaises(FileExistsError):
                TOOL.prepare(source, failed, pin, len(original), TOOL.DEFAULT_BYTES)
            fresh = base / "fresh"

            def observe_publish(pending, final):
                self.assertFalse(Path(final).exists())
                self.assertEqual(json.loads(Path(pending).read_text()), observed[0])
                return real_rename(pending, final)

            with mock.patch.object(TOOL.os, "rename", observe_publish):
                report = TOOL.prepare(source, fresh, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(json.loads((fresh / "manifest.json").read_text()), report)
            self.assertEqual(sorted(p.name for p in fresh.iterdir()),
                             ["initrd.expanded.cpio", "manifest.json"])
            self.assertEqual(source.read_bytes(), original)

    def test_corrupt_saved_output_cannot_publish_verified_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "stock.img"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_fsync = os.fsync
            for fault in ("same-size-corruption", "truncated"):
                with self.subTest(fault=fault):
                    out = base / fault
                    calls = []
                    def corrupt_after_sync(fd):
                        real_fsync(fd)
                        calls.append(fd)
                        saved = out / "initrd.expanded.cpio"
                        with saved.open("r+b") as damaged:
                            if fault == "same-size-corruption":
                                damaged.seek(0)
                                damaged.write(b"X")
                            else:
                                damaged.truncate(len(self.main) - 1)
                    with mock.patch.object(TOOL.os, "fsync", corrupt_after_sync):
                        with self.assertRaisesRegex(OSError, "saved output differs"):
                            TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                    self.assertEqual(len(calls), 1)
                    self.assertEqual(sorted(p.name for p in out.iterdir()),
                                     ["initrd.expanded.cpio"])
                    self.assertNotEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)
                    self.assertEqual(source.read_bytes(), original)

    @unittest.skipUnless(hasattr(os, "mkfifo"), "FIFO control requires POSIX")
    def test_fifo_refused_without_waiting_for_a_writer(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); fifo = base / "input-fifo"; out = base / "prepared"
            os.mkfifo(fifo)
            result = subprocess.run([sys.executable, str(PATH), str(fifo),
                                     "--source-sha256", "0" * 64, "--output-dir", str(out)],
                                    capture_output=True, timeout=2)
            self.assertEqual(result.returncode, 2)
            self.assertIn(b"not a bounded regular file", result.stderr)
            self.assertFalse(out.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
