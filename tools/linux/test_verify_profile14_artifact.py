"""CLI regression for malformed LZMA members in profile-14 archives."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

from verify_profile14_artifact import IMAGE_BYTES, MANIFEST, MEMBERS

SOURCE = "a" * 40


class Profile14ArtifactTest(unittest.TestCase):
    def test_corrupt_lzma_members_are_controlled_refusals(self):
        image = bytes(IMAGE_BYTES)
        digest = hashlib.sha256(image).hexdigest()
        files = dict(zip(MEMBERS, (image, b"elf", b"map",
            f"image-bytes {IMAGE_BYTES}\nimage-sha256 {digest}\n".encode(),
            (f"source_commit={SOURCE}\nworkflow_run=1\nrun_attempt=1\ncompiler=test\n"
             "qualification=host-and-aarch64-diagnostics-only\n"
             "pinned_kernel_replay=not-run-kernel-unavailable\n").encode())))
        files[MANIFEST] = "".join(f"{hashlib.sha256(files[name]).hexdigest()}  {name}\n"
                                  for name in MEMBERS).encode()
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "artifact.zip"
            with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_LZMA) as archive:
                for name, data in files.items():
                    archive.writestr(name, data)
            original = path.read_bytes()
            with zipfile.ZipFile(path) as archive:
                offsets = {info.filename: info.header_offset for info in archive.infolist()}

            def run(data):
                path.write_bytes(data)
                return subprocess.run([sys.executable, str(Path(__file__).with_name("verify_profile14_artifact.py")),
                    str(path), "--archive-sha", hashlib.sha256(data).hexdigest(),
                    "--source", SOURCE, "--run", "1", "--attempt", "1"],
                    capture_output=True, text=True, timeout=20,
                    env={**os.environ, "PYTHONOPTIMIZE": os.environ.get("PYTHONOPTIMIZE", "0")})

            control = run(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertIn("not-run-kernel-unavailable", control.stdout)
            for name, offset in offsets.items():
                with self.subTest(name=name):
                    damaged = bytearray(original)
                    name_len, extra_len = struct.unpack_from("<HH", damaged, offset + 26)
                    # ZIP LZMA prefix: two version bytes, two property-size bytes,
                    # then the LZMA filter properties. 0xff is an invalid first property.
                    damaged[offset + 30 + name_len + extra_len + 4] = 255
                    result = run(damaged)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertIn("Profile 14 artifact refused:", result.stderr)
                    self.assertNotIn("Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
