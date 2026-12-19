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
import struct
import zlib
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

PATH = Path(__file__).resolve().parents[1] / "tools/linux/prepare_stock_initramfs.py"
SPEC = importlib.util.spec_from_file_location("stock_initramfs", PATH)
TOOL = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOL)


def record(name, data=b"", *, ino=1, mode=stat.S_IFREG | 0o644,
           links=1, crc=False, uid=123, gid=456, mtime=9876, name_padding=0):
    # Independent newc fixture writer: fields in the documented on-wire order.
    name = name.encode() + b"\0" * (1 + name_padding)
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

    def test_gzip_decoder_input_is_bounded_across_many_members(self):
        from unittest.mock import patch
        import random
        data = random.Random(42).randbytes(256 * 1024)
        large = record("data", data) + TRAILER
        source = packed(large) + packed(self.early) * 128
        expected = large + self.early * 128
        original = TOOL.zlib.decompressobj
        input_sizes = []

        class ObservedDecoder:
            def __init__(self, *args):
                self.inner = original(*args)

            def decompress(self, data, max_length):
                input_sizes.append(len(data))
                return self.inner.decompress(data, max_length)

            def __getattr__(self, name):
                return getattr(self.inner, name)

        with patch.object(TOOL.zlib, "decompressobj", ObservedDecoder):
            result, receipt = TOOL.expand_bytes(source, len(expected))
        self.assertEqual(result, expected)
        self.assertEqual(receipt["gzip_members"], 129)
        self.assertTrue(input_sizes)
        self.assertLessEqual(max(input_sizes), 64 * 1024)
        with self.assertRaises(TOOL.FormatError):
            TOOL.expand_bytes(source, len(expected) - 1)

    def test_padding_is_added_only_between_archive_spans(self):
        source = b"\0" + packed(self.main) + b"\0" * 3 + packed(self.early)
        expected = b"\0" * 4 + self.main + b"\0" * 4 + self.early
        result, receipt = TOOL.expand_bytes(source)
        self.assertEqual(result, expected)
        self.assertEqual(receipt["inserted_inter_archive_zero_bytes"], 4)

    def test_large_zero_padding_and_nonzero_boundary(self):
        pad = b"\0" * (1024 * 1024)
        source = self.early + pad + packed(self.main) + pad
        expected = self.early + pad + self.main + pad
        self.assertEqual(TOOL.expand_bytes(source, len(expected))[0], expected)
        for data in (bytes(pad + b"x"), bytearray(pad + b"x")):
            self.assertEqual(TOOL.zero_end(data, 7), len(pad))
            self.assertEqual(TOOL.zero_end(data, len(pad)), len(pad))
            self.assertEqual(TOOL.zero_end(data, len(data)), len(data))
        with self.assertRaises(TOOL.FormatError):
            TOOL.expand_bytes(source + b"x", len(expected) + 1)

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

    def test_padded_names_and_unsigned_crc_preserved(self):
        # namesize may include extra NUL bytes; the archive must remain exact.
        payload = bytes((0, 127, 128, 255, 255))
        for extra in (1, 2, 3, 7):
            with self.subTest(extra=extra):
                entry = record("f", payload, crc=True, name_padding=extra)
                raw = entry + TRAILER
                for source in (raw, packed(raw)):
                    actual, receipt = TOOL.expand_bytes(source, len(raw))
                    self.assertEqual(actual, raw)
                    self.assertEqual(receipt["cpio_archives"][0]["sha256"],
                                     hashlib.sha256(raw).hexdigest())
                    self.assertEqual(receipt["cpio_archives"][0]["entries_including_trailer"], 2)
                    with self.assertRaises(TOOL.FormatError):
                        TOOL.expand_bytes(source, len(raw) - 1)
                damaged = bytearray(raw)
                damaged[112] = 0x41  # Nonzero byte after the first name terminator.
                for source in (bytes(damaged), packed(bytes(damaged))):
                    with self.assertRaises(TOOL.FormatError):
                        TOOL.expand_bytes(source)
                damaged_crc = bytearray(raw)
                damaged_crc[109] = ord("0") if damaged_crc[109] != ord("0") else ord("1")
                with self.assertRaises(TOOL.FormatError):
                    TOOL.expand_bytes(packed(bytes(damaged_crc)))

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

    @unittest.skipUnless(hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"),
                         "requires POSIX FIFO support")
    def test_replaced_saved_payload_fifo_is_refused_without_waiting(self):
        import signal
        for replace_at in (1, 2):
            with self.subTest(replace_at=replace_at), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp); source = base / "stock.img"; out = base / "prepared"
                original = packed(self.main)
                source.write_bytes(original)
                pin = hashlib.sha256(original).hexdigest()
                real_sync = os.fsync
                calls = 0
                def swap_payload(fd):
                    nonlocal calls
                    real_sync(fd)
                    calls += 1
                    if calls == replace_at:
                        saved = out / "initrd.expanded.cpio"
                        saved.rename(out / "previous.cpio")
                        os.mkfifo(saved)
                def timed_out(signum, frame):
                    raise TimeoutError("blocked opening replaced FIFO")
                handler = signal.signal(signal.SIGALRM, timed_out)
                try:
                    signal.alarm(2)
                    with patch.object(TOOL.os, "fsync", side_effect=swap_payload):
                        with self.assertRaisesRegex(OSError, "saved output"):
                            TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                finally:
                    signal.alarm(0)
                    signal.signal(signal.SIGALRM, handler)
                self.assertFalse((out / "manifest.json").exists())
                self.assertFalse((out / ".manifest.pending").exists())
                self.assertEqual(source.read_bytes(), original)

    @unittest.skipUnless(hasattr(os, "O_NONBLOCK"), "Preparation requires POSIX")
    def test_failed_receipt_sync_does_not_publish_final_manifest(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "prepared"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_sync = os.fsync
            calls = []
            def fail_receipt_sync(fd):
                calls.append(fd)
                if len(calls) == 2:
                    raise OSError("simulated receipt sync failure")
                return real_sync(fd)
            with patch.object(TOOL.os, "fsync", side_effect=fail_receipt_sync):
                with self.assertRaisesRegex(OSError, "receipt sync failure"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(len(calls), 2)
            self.assertEqual(source.read_bytes(), original)
            self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)
            self.assertFalse((out / "manifest.json").exists())

    def test_source_changed_during_expansion_refuses_publication(self):
        # Mutate only a disposable fixture after the first pinned read.
        # Recheck must refuse both a same-size change and growth over the cap.
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            original = packed(self.main)
            pin = hashlib.sha256(original).hexdigest()
            expand = TOOL.expand_bytes
            for name, changed, message in (
                ("same-size", original[:-1] + bytes([original[-1] ^ 1]),
                 "input identity/content changed"),
                ("grown", original + b"x", "input grew during verification"),
            ):
                with self.subTest(name=name):
                    source = base / (name + ".img")
                    out = base / name
                    source.write_bytes(original)
                    before = source.stat()

                    def mutate_after_read(data, limit):
                        self.assertEqual(data, original)
                        result = expand(data, limit)
                        source.write_bytes(changed)
                        os.utime(source, ns=(before.st_atime_ns, before.st_mtime_ns))
                        return result

                    with patch.object(TOOL, "expand_bytes", side_effect=mutate_after_read):
                        with self.assertRaisesRegex(TOOL.FormatError, message):
                            TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                    self.assertFalse(out.exists())
                    self.assertEqual(source.read_bytes(), changed)
                    source.write_bytes(original)
                    result = TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                    self.assertTrue(result["saved_output_verified"])
                    self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)

    @unittest.skipUnless(os.name == "posix", "POSIX directory rename control")
    def test_source_path_replaced_during_expansion_refuses_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            parent = base / "input"
            parent.mkdir()
            source = parent / "stock.img"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            out = base / "prepared"
            expand = TOOL.expand_bytes

            def replace_parent(data, limit):
                result = expand(data, limit)
                parent.rename(base / "original")
                parent.mkdir()
                source.write_bytes(packed(self.early))
                return result

            with patch.object(TOOL, "expand_bytes", side_effect=replace_parent):
                with self.assertRaisesRegex(TOOL.FormatError, "input path identity changed"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertFalse(out.exists())
            self.assertEqual((base / "original" / "stock.img").read_bytes(), original)
            self.assertEqual(source.read_bytes(), packed(self.early))

    def test_source_changed_during_receipt_sync_refuses_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "prepared"
            original = packed(self.main)
            changed = original + b"x"
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_sync = os.fsync
            calls = []
            def mutate_during_receipt_sync(fd):
                real_sync(fd)
                calls.append(fd)
                if len(calls) == 2:
                    source.write_bytes(changed)
            with patch.object(TOOL.os, "fsync", side_effect=mutate_during_receipt_sync):
                with self.assertRaisesRegex(TOOL.FormatError, "input identity/content changed"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(len(calls), 2)
            self.assertEqual(source.read_bytes(), changed)
            self.assertFalse((out / "manifest.json").exists())
            self.assertFalse((out / ".manifest.pending").exists())
            source.write_bytes(original)
            receipt = TOOL.prepare(source, base / "retry", pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertTrue(receipt["saved_output_verified"])

    def test_payload_changed_during_receipt_sync_refuses_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "failed"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_sync = TOOL.os.fsync
            calls = []
            def corrupt_during_receipt_sync(fd):
                real_sync(fd)
                calls.append(fd)
                if len(calls) == 2:
                    with (out / "initrd.expanded.cpio").open("r+b") as payload:
                        payload.write(b"X")
            with patch.object(TOOL.os, "fsync", side_effect=corrupt_during_receipt_sync):
                with self.assertRaisesRegex(OSError, "saved output differs"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(len(calls), 2)
            self.assertFalse((out / "manifest.json").exists())
            self.assertFalse((out / ".manifest.pending").exists())
            self.assertEqual(source.read_bytes(), original)
            receipt = TOOL.prepare(source, base / "retry", pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertTrue(receipt["saved_output_verified"])

    def test_payload_fsync_failure_has_no_completion_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            failed = base / "failed"
            with patch.object(TOOL.os, "fsync", side_effect=OSError("payload sync failed")) as sync:
                with self.assertRaisesRegex(OSError, "payload sync failed"):
                    TOOL.prepare(source, failed, pin, len(original), TOOL.DEFAULT_BYTES)
                sync.assert_called_once()
            self.assertFalse((failed / "manifest.json").exists())
            self.assertEqual(source.read_bytes(), original)
            retry = base / "retry"
            receipt = TOOL.prepare(source, retry, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertTrue(receipt["saved_output_verified"])
            self.assertEqual((retry / "initrd.expanded.cpio").read_bytes(), self.main)
            self.assertEqual(json.loads((retry / "manifest.json").read_text()), receipt)

    def test_payload_readback_corruption_has_no_completion_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "failed"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_sync = TOOL.os.fsync
            def corrupt_after_sync(fd):
                real_sync(fd)
                with (out / "initrd.expanded.cpio").open("r+b") as payload:
                    payload.write(b"X")  # same size, different content
            with patch.object(TOOL.os, "fsync", side_effect=corrupt_after_sync):
                with self.assertRaisesRegex(OSError, "saved output differs"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertFalse((out / "manifest.json").exists())
            self.assertEqual((out / "initrd.expanded.cpio").stat().st_size, len(self.main))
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


    def test_readback_rejects_growth_with_bounded_reads(self):
        with tempfile.TemporaryDirectory() as tmp:
            payload = Path(tmp) / "payload"
            original = b"abcd"
            payload.write_bytes(original)
            real_fstat, real_fdopen = TOOL.os.fstat, TOOL.os.fdopen
            observed = []
            grew = False

            def grow_after_stat(fd):
                nonlocal grew
                info = real_fstat(fd)
                if not grew:
                    grew = True
                    with payload.open("ab") as writer:
                        writer.write(b"x" * (2 * 1024 * 1024))
                return info

            class CountingReader:
                def __init__(self, stream):
                    self.stream = stream
                def __enter__(self):
                    return self
                def __exit__(self, *args):
                    self.stream.close()
                def fileno(self):
                    return self.stream.fileno()
                def readable(self):
                    return True
                def readinto(self, buffer):
                    count = self.stream.readinto(buffer)
                    observed.append(count)
                    return count
                def read(self, size=-1):
                    data = self.stream.read(size)
                    observed.append(len(data))
                    return data

            def counted_open(fd, *args, **kwargs):
                return CountingReader(real_fdopen(fd, *args, **kwargs))

            with patch.object(TOOL.os, "fstat", side_effect=grow_after_stat), \
                    patch.object(TOOL.os, "fdopen", side_effect=counted_open):
                with self.assertRaisesRegex(OSError, "saved output differs"):
                    TOOL.verify_saved_output(payload, hashlib.sha256(original).hexdigest(),
                                             len(original))
            self.assertTrue(grew)
            self.assertLessEqual(sum(observed), len(original) + 1)

    def test_receipt_corrupted_during_sync_refuses_publication(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "failed"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            real_sync = os.fsync
            calls = []
            def corrupt_receipt(fd):
                real_sync(fd)
                calls.append(fd)
                if len(calls) == 2:
                    with (out / ".manifest.pending").open("r+b") as receipt:
                        receipt.write(b"X")
            with patch.object(TOOL.os, "fsync", side_effect=corrupt_receipt):
                with self.assertRaisesRegex(OSError, "saved output differs"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertFalse((out / "manifest.json").exists())
            self.assertFalse((out / ".manifest.pending").exists())
            self.assertEqual(source.read_bytes(), original)
            result = TOOL.prepare(source, base / "retry", pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(json.loads((base / "retry" / "manifest.json").read_text()), result)

    def test_existing_final_receipt_is_not_overwritten(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "prepared"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            sentinel = b"previous receipt must survive"
            real_sync = os.fsync
            calls = []
            def create_competing_receipt(fd):
                real_sync(fd)
                calls.append(fd)
                if len(calls) == 2:
                    (out / "manifest.json").write_bytes(sentinel)
            with patch.object(TOOL.os, "fsync", side_effect=create_competing_receipt):
                with self.assertRaises(FileExistsError):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual((out / "manifest.json").read_bytes(), sentinel)
            self.assertFalse((out / ".manifest.pending").exists())
            self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)
            self.assertEqual(source.read_bytes(), original)

    def test_receipt_link_failure_cleans_pending_and_preserves_retry(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp); source = base / "stock.img"; out = base / "failed"
            original = packed(self.main)
            source.write_bytes(original)
            pin = hashlib.sha256(original).hexdigest()
            def refuse_link(pending, final):
                self.assertEqual(pending, out / ".manifest.pending")
                self.assertEqual(final, out / "manifest.json")
                self.assertTrue(json.loads(pending.read_text())["saved_output_verified"])
                self.assertFalse(final.exists())
                raise OSError("simulated receipt link failure")
            with patch.object(TOOL.os, "link", side_effect=refuse_link) as link:
                with self.assertRaisesRegex(OSError, "receipt link failure"):
                    TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
                link.assert_called_once()
            self.assertFalse((out / "manifest.json").exists())
            self.assertFalse((out / ".manifest.pending").exists())
            self.assertEqual((out / "initrd.expanded.cpio").read_bytes(), self.main)
            self.assertEqual(source.read_bytes(), original)
            with self.assertRaises(FileExistsError):
                TOOL.prepare(source, out, pin, len(original), TOOL.DEFAULT_BYTES)
            retry = base / "retry"
            receipt = TOOL.prepare(source, retry, pin, len(original), TOOL.DEFAULT_BYTES)
            self.assertEqual(json.loads((retry / "manifest.json").read_text()), receipt)
            self.assertEqual((retry / "initrd.expanded.cpio").read_bytes(), self.main)



    def test_cpio_filename_extent_boundary_in_raw_and_gzip_members(self):
        # The on-wire namesize counts the NUL, not just the path bytes.
        valid = record("a" * 4095, b"payload", crc=True) + TRAILER
        invalid = record("a" * 4096, b"payload", crc=True) + TRAILER
        for encode in (lambda data: data, packed):
            with self.subTest(encoded=encode is packed):
                original = self.early + encode(valid)
                expected = self.early + valid
                expanded, receipt = TOOL.expand_bytes(original, len(expected))
                self.assertEqual(expanded, expected)
                self.assertEqual(receipt["cpio_archives"][1]["sha256"],
                                 hashlib.sha256(valid).hexdigest())
                with self.assertRaises(TOOL.FormatError):
                    TOOL.expand_bytes(original, len(expected) - 1)
                with self.assertRaisesRegex(TOOL.FormatError, "filename extent"):
                    TOOL.expand_bytes(self.early + encode(invalid))

    def test_gzip_optional_header_across_input_chunk_boundary(self):
        # RFC 1952 optional fields: an extra field and long filename cross
        # the decoder input window, with a header CRC and a second member.
        extra = b"XY" * 32765
        header = (b"\x1f\x8b\x08\x1e" + b"\0" * 6 +
                  struct.pack("<H", len(extra)) + extra +
                  b"stock-initramfs.img\0comment\0")
        crc = struct.pack("<H", zlib.crc32(header) & 0xffff)
        first = header + crc + packed(self.main)[10:]
        second = packed(self.early)
        expected = self.main + self.early
        result, receipt = TOOL.expand_bytes(first + second, len(expected))
        self.assertEqual(result, expected)
        self.assertEqual(receipt["gzip_members"], 2)
        self.assertEqual([m["source_offset"] for m in receipt["members"]], [0, len(first)])
        self.assertEqual([m["source_bytes"] for m in receipt["members"]], [len(first), len(second)])
        self.assertEqual(receipt["members"][0]["source_sha256"], hashlib.sha256(first).hexdigest())
        bad = bytearray(first)
        bad[len(header)] ^= 1
        for damaged in (bytes(bad) + second, first[:65536], first[:-1]):
            with self.subTest(length=len(damaged)):
                with self.assertRaises(TOOL.FormatError):
                    TOOL.expand_bytes(damaged, len(expected))
        with self.assertRaises(TOOL.FormatError):
            TOOL.expand_bytes(first + second, len(expected) - 1)

if __name__ == "__main__":
    unittest.main(verbosity=2)
