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


def fixture(method):
    image = bytes(2 * 1024 * 1024)
    members = {
        "linux-direct-elf4.bin": image,
        "linux-direct-elf4.elf": b"synthetic ELF",
        "linux-direct-elf4.map": b"synthetic map",
        "SHA256SUMS.linux-direct.txt": f"image-bytes {len(image)}\nimage-sha256 {digest(image)}\n".encode(),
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


    def test_receipt_provenance_with_recomputed_hashes(self):
        original, names = fixture(zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            members = {name: archive.read(name) for name in names}
        cases = (
            (f"source_commit={SOURCE}", "source_commit=" + "b" * 40, "receipt provenance mismatch"),
            (f"workflow_run={RUN}", "workflow_run=124", "receipt provenance mismatch"),
            (f"run_attempt={ATTEMPT}", "run_attempt=2", "receipt provenance mismatch"),
            ("compiler=fixture", "compiler=", "invalid compiler or qualification"),
            ("qualification=host-and-aarch64-diagnostics-only", "qualification=hardware-passed", "invalid compiler or qualification"),
            ("pinned_kernel_replay=not-run-kernel-unavailable", "pinned_kernel_replay=unknown", "invalid replay outcome"),
            ("pinned_kernel_replay=not-run-kernel-unavailable", "pinned_kernel_replay=passed", None),
        )
        for old, new, expected_error in cases:
            with self.subTest(field=old):
                updated = dict(members)
                receipt = updated["BUILD_INFO.txt"]
                self.assertEqual(receipt.count(old.encode()), 1)
                updated["BUILD_INFO.txt"] = receipt.replace(old.encode(), new.encode())
                updated["SHA256SUMS.artifact"] = "".join(
                    f"{digest(updated[name])}  {name}\n" for name in names if name != "SHA256SUMS.artifact"
                ).encode()
                stream = io.BytesIO()
                with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_DEFLATED) as archive:
                    for name in names:
                        archive.writestr(name, updated[name])
                result = self.run_cli(stream.getvalue())
                if expected_error is None:
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn("pinned_kernel_replay=passed", result.stdout)
                    self.assertEqual(result.stderr, "")
                else:
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertIn(expected_error, result.stderr)
                    self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
