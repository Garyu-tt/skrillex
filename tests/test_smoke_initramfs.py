# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent structural checks of the generated smoke boot fixture."""
import gzip
import os
import platform
import selectors
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import unittest

from tools.linux import make_smoke_initramfs as smoke

ROOT = Path(__file__).resolve().parents[1]


def unpack_newc(archive):
    """Read newc records without using the producer's padding or header helpers."""
    pos = 0
    result = []
    while pos < len(archive):
        if archive[pos:pos + 6] != b"070701":
            raise ValueError("invalid newc signature")
        fields = [int(archive[pos + 6 + i * 8:pos + 14 + i * 8], 16)
                  for i in range(13)]
        size, namesize = fields[6], fields[11]
        start = pos + 110
        name = archive[start:start + namesize]
        if not name.endswith(b"\0"):
            raise ValueError("unterminated record name")
        data_start = (start + namesize + 3) & ~3
        data_end = data_start + size
        pos = (data_end + 3) & ~3
        if pos > len(archive):
            raise ValueError("truncated record")
        result.append((name[:-1], fields, archive[data_start:data_end]))
        if name == b"TRAILER!!!\0":
            if pos != len(archive):
                raise ValueError("unexpected trailing bytes")
            return result
    raise ValueError("missing trailer")


class SmokeInitramfsTest(unittest.TestCase):
    def test_elf_load_segment_and_entry(self):
        image = smoke.make_init()
        fields = struct.unpack_from("<16sHHIQQQIHHHHHH", image)
        self.assertEqual(fields[0][:7], b"\x7fELF\x02\x01\x01")
        self.assertEqual(fields[1:4], (2, 62, 1))
        entry, phoff = fields[4:6]
        self.assertEqual(fields[8:11], (64, 56, 1))
        kind, flags, off, vaddr, paddr, filesz, memsz, align = struct.unpack_from(
            "<IIQQQQQQ", image, phoff)
        self.assertEqual((kind, flags, off, vaddr, paddr, align),
                         (1, 5, 0, 0x400000, 0x400000, 4096))
        self.assertEqual(filesz, len(image))
        self.assertEqual(memsz, filesz)
        self.assertEqual(entry - vaddr + off, 0x100)
        self.assertTrue(image.endswith(b"SKRILLEX_INIT_OK\n"))

    def test_newc_members_and_reproducibility(self):
        image = smoke.make_init()
        compressed = smoke.make_initramfs(image)
        self.assertEqual(compressed, smoke.make_initramfs(image))
        self.assertEqual(compressed[4:8], bytes(4))  # gzip mtime
        rows = unpack_newc(gzip.decompress(compressed))
        self.assertEqual([row[0] for row in rows],
                         [b"dev", b"dev/console", b"init", b"TRAILER!!!"])
        self.assertEqual([row[1][1] for row in rows],
                         [0o40755, 0o20600, 0o100755, 0])
        self.assertEqual(rows[1][1][9:11], [5, 1])
        self.assertEqual(rows[2][2], image)
        self.assertEqual([row[2] for row in (rows[0], rows[1], rows[3])], [b"", b"", b""])

    def test_newc_padding_preserves_binary_payload(self):
        for length in range(9):
            with self.subTest(length=length):
                payload = bytes(range(length))
                raw = gzip.decompress(smoke.make_initramfs(payload))
                rows = unpack_newc(raw)
                self.assertEqual(rows[2][1][6], length)
                self.assertEqual(rows[2][2], payload)
                self.assertEqual(rows[-1][0], b"TRAILER!!!")
                self.assertEqual(len(raw) % 4, 0)

    def test_cli_rejects_same_output_path_without_overwriting(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "existing"
            output.write_bytes(b"original")
            result = subprocess.run(
                [sys.executable, str(ROOT / "tools/linux/make_smoke_initramfs.py"),
                 str(output), "--init-elf", str(output)],
                capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 2)
            self.assertIn("must be different files", result.stderr)
            self.assertEqual(output.read_bytes(), b"original")

    @unittest.skipUnless(sys.platform == "linux" and platform.machine() == "x86_64",
                         "requires a native x86-64 Linux host")
    def test_native_init_writes_marker_and_remains_alive(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "init.elf"
            # Exercise the exact /init payload carried by the compressed archive.
            rows = unpack_newc(gzip.decompress(smoke.make_initramfs(smoke.make_init())))
            payload, = (row[2] for row in rows if row[0] == b"init")
            elf.write_bytes(payload)
            elf.chmod(0o700)
            with subprocess.Popen([str(elf)], stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE) as child:
                try:
                    with selectors.DefaultSelector() as selector:
                        selector.register(child.stdout, selectors.EVENT_READ)
                        expected = b"SKRILLEX_INIT_OK\n"
                        received = bytearray()
                        deadline = time.monotonic() + 5
                        while len(received) < len(expected):
                            remaining = deadline - time.monotonic()
                            self.assertGreater(remaining, 0, "incomplete init output")
                            self.assertTrue(selector.select(timeout=remaining), "no init output")
                            chunk = os.read(child.stdout.fileno(), 4096)
                            self.assertTrue(chunk, "init closed stdout")
                            received.extend(chunk)
                    self.assertEqual(received, expected)
                    self.assertIsNone(child.poll(), "init exited instead of waiting")
                finally:
                    child.kill()
                    child.communicate(timeout=5)

    def test_cli_rejects_hardlinked_outputs_without_overwriting(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "existing.gz"
            elf = Path(tmp) / "existing.elf"
            archive.write_bytes(b"previous artifact")
            try:
                os.link(archive, elf)
            except OSError as error:
                self.skipTest(f"hard links unavailable: {error}")
            result = subprocess.run(
                [sys.executable, str(ROOT / "tools/linux/make_smoke_initramfs.py"),
                 str(archive), "--init-elf", str(elf)],
                capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn("same file", result.stderr)
            self.assertEqual(archive.read_bytes(), b"previous artifact")
            self.assertEqual(elf.read_bytes(), b"previous artifact")

    def test_cli_outputs_match_library(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "smoke.cpio.gz"
            elf = Path(tmp) / "init.elf"
            subprocess.run([sys.executable, str(ROOT / "tools/linux/make_smoke_initramfs.py"),
                            str(archive), "--init-elf", str(elf)], check=True, timeout=10)
            self.assertEqual(elf.read_bytes(), smoke.make_init())
            self.assertEqual(archive.read_bytes(), smoke.make_initramfs(elf.read_bytes()))


if __name__ == "__main__":
    unittest.main()
