"""CLI regression for corrupt LZMA streams in profile-14 artifacts."""
import hashlib
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

try:
    import lzma
except ImportError:
    lzma = None

VERIFIER = Path(__file__).resolve().parents[1] / "tools/linux/verify_profile14_artifact.py"
SOURCE = "1" * 40
RUN = "123"
ATTEMPT = "1"
IMAGE_BYTES = 2 * 1024 * 1024


def digest(data):
    return hashlib.sha256(data).hexdigest()


def build(path, method):
    image = b"\0" * IMAGE_BYTES
    members = {
        "linux-direct-elf4.bin": image,
        "linux-direct-elf4.elf": b"synthetic elf",
        "linux-direct-elf4.map": b"synthetic map",
        "SHA256SUMS.linux-direct.txt": (
            f"image-bytes {IMAGE_BYTES}\nimage-sha256 {digest(image)}\n".encode("ascii")
        ),
        "BUILD_INFO.txt": (
            f"source_commit={SOURCE}\nworkflow_run={RUN}\nrun_attempt={ATTEMPT}\n"
            "compiler=fixture\nqualification=host-and-aarch64-diagnostics-only\n"
            "pinned_kernel_replay=not-run-kernel-unavailable\n"
        ).encode("ascii"),
    }
    members["SHA256SUMS.artifact"] = "".join(
        f"{digest(data)}  {name}\n" for name, data in members.items()
    ).encode("ascii")
    with zipfile.ZipFile(path, "w", compression=method) as archive:
        for name, data in members.items():
            archive.writestr(name, data)
    return tuple(members)


def invoke(path):
    return subprocess.run(
        [sys.executable, *(["-O"] if sys.flags.optimize else []), str(VERIFIER),
         str(path), "--archive-sha", digest(path.read_bytes()), "--source", SOURCE,
         "--run", RUN, "--attempt", ATTEMPT],
        capture_output=True, text=True, timeout=30,
    )


class ArtifactLzmaTests(unittest.TestCase):
    def test_valid_stored_and_deflated(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "artifact.zip"
            for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                with self.subTest(method=method):
                    build(path, method)
                    result = invoke(path)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertIn("not-run-kernel-unavailable", result.stdout)

    @unittest.skipIf(lzma is None, "Python lacks optional LZMA support")
    def test_valid_and_corrupt_lzma_members(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "artifact.zip"
            names = build(path, zipfile.ZIP_LZMA)
            original = path.read_bytes()
            result = invoke(path)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("not-run-kernel-unavailable", result.stdout)
            with zipfile.ZipFile(path) as archive:
                offsets = {name: archive.getinfo(name).header_offset for name in names}
            for name, offset in offsets.items():
                with self.subTest(member=name):
                    damaged = bytearray(original)
                    name_length, extra_length = struct.unpack_from("<HH", damaged, offset + 26)
                    data_offset = offset + 30 + name_length + extra_length
                    # ZIP LZMA has a four-byte header followed by LZMA1 properties.
                    # 0xff is an invalid first LZMA1 property; central metadata is unchanged.
                    damaged[data_offset + 4] = 0xff
                    path.write_bytes(damaged)
                    with zipfile.ZipFile(path) as archive:
                        with self.assertRaises(lzma.LZMAError):
                            archive.read(name)
                    # Recompute the supplied outer digest to reach the decompression path.
                    result = invoke(path)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertIn("Profile 14 artifact refused:", result.stderr)
                    self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
