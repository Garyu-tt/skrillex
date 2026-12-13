"""CLI regression for malformed compressed profile-14 archive members."""
import hashlib
import importlib.util
import io
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/verify_profile14_artifact.py"
SOURCE = "a" * 40
RUN = "123"
ATTEMPT = "1"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture(method, image_size=2 * 1024 * 1024):
    image = bytes(image_size)
    members = {
        "linux-direct-elf4.bin": image,
        "linux-direct-elf4.elf": b"synthetic ELF",
        "linux-direct-elf4.map": b"synthetic map",
        "SHA256SUMS.linux-direct.txt": f"image-bytes {2 * 1024 * 1024}\nimage-sha256 {digest(image)}\n".encode(),
        "BUILD_INFO.txt": (f"source_commit={SOURCE}\nworkflow_run={RUN}\nrun_attempt={ATTEMPT}\n"
                           "compiler=fixture\nqualification=host-and-aarch64-diagnostics-only\n"
                           "pinned_kernel_replay=not-run-kernel-unavailable\n").encode(),
    }
    members["SHA256SUMS.artifact"] = "".join(f"{digest(data)}  {name}\n" for name, data in members.items()).encode()
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, "w", compression=method) as archive:
        for name, data in members.items():
            archive.writestr(name, data)
    return stream.getvalue(), tuple(members)


class Profile14CompressionTests(unittest.TestCase):
    def run_cli(self, data):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "artifact.zip"
            path.write_bytes(data)
            return subprocess.run([sys.executable, *(["-O"] if sys.flags.optimize else []), str(SCRIPT), str(path),
                                   "--archive-sha", digest(data), "--source", SOURCE, "--run", RUN,
                                   "--attempt", ATTEMPT], capture_output=True, text=True, timeout=30)

    def test_valid_controls(self):
        methods = [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            with self.subTest(method=method):
                result = self.run_cli(fixture(method)[0])
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", result.stdout)
                self.assertEqual(result.stderr, "")

    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_corrupt_lzma_properties(self):
        from lzma import LZMAError

        original, names = fixture(zipfile.ZIP_LZMA)
        for name in names:
            with self.subTest(name=name):
                data = bytearray(original)
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    offset = archive.getinfo(name).header_offset
                name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
                payload = offset + 30 + name_length + extra_length
                # ZIP LZMA header is two version bytes, a two-byte property size,
                # then the LZMA1 property bytes. 0xff is not a valid property.
                self.assertGreaterEqual(struct.unpack_from("<H", data, payload + 2)[0], 1)
                data[payload + 4] = 0xff
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    with self.assertRaises(LZMAError):
                        archive.read(name)
                result = self.run_cli(data)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn("Profile 14 artifact refused:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


    @unittest.skipUnless(importlib.util.find_spec("bz2") is not None, "BZIP2 unavailable")
    def test_corrupt_bzip2_magic(self):
        original, names = fixture(zipfile.ZIP_BZIP2)
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", control.stdout)
        self.assertEqual(control.stderr, "")
        for name in names:
            with self.subTest(name=name):
                data = bytearray(original)
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    offset = archive.getinfo(name).header_offset
                name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
                payload = offset + 30 + name_length + extra_length
                self.assertEqual(data[payload:payload + 3], b"BZh")
                data[payload] = 0
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    with self.assertRaises(OSError):
                        archive.read(name)
                result = self.run_cli(data)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn("Profile 14 artifact refused:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


    def test_corrupt_deflate_reserved_block_type(self):
        import zlib

        original, names = fixture(zipfile.ZIP_DEFLATED)
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertEqual(control.stderr, "")
        for name in names:
            with self.subTest(name=name):
                data = bytearray(original)
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    offset = archive.getinfo(name).header_offset
                name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
                payload = offset + 30 + name_length + extra_length
                # BTYPE=3 is reserved in the first raw DEFLATE block header.
                self.assertNotEqual(data[payload] & 6, 6)
                data[payload] |= 6
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    with self.assertRaises(zlib.error):
                        archive.read(name)
                result = self.run_cli(data)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn("Profile 14 artifact refused:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


    def test_short_image_with_consistent_digests(self):
        declared = 2 * 1024 * 1024
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            control = self.run_cli(fixture(method)[0])
            self.assertEqual(control.returncode, 0, control.stderr)
            for size in (1, declared - 1):
                with self.subTest(method=method, size=size):
                    original, names = fixture(method, image_size=size)
                    data = bytearray(original)
                    with zipfile.ZipFile(io.BytesIO(data)) as archive:
                        local = archive.getinfo(names[0]).header_offset
                        central = archive.start_dir
                    self.assertEqual(data[central:central + 4], b'PK\x01\x02')
                    struct.pack_into('<I', data, local + 22, declared)
                    struct.pack_into('<I', data, central + 24, declared)
                    with zipfile.ZipFile(io.BytesIO(data)) as archive:
                        self.assertEqual(archive.getinfo(names[0]).file_size, declared)
                        self.assertEqual(len(archive.read(names[0])), size)
                    result = self.run_cli(data)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, '')
                    self.assertIn('wrong decoded image size', result.stderr)
                    self.assertNotIn('Traceback', result.stderr)


if __name__ == "__main__":
    unittest.main()
