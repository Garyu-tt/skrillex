"""Exercise the actual ELF4 builder's receipt code without cross-compiling."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BUILDER = ROOT / "tools/exoboot/build_linux_direct_runtime.sh"


@unittest.skipUnless(sys.platform.startswith("linux"), "Linux builder")
class RawReceiptFileTest(unittest.TestCase):
    def test_only_exact_regular_output_receives_receipt(self):
        source = BUILDER.read_text(encoding="utf-8")
        marker = """python3 - "$out" "$image" "$variant" <<'PY'\n"""
        code = source.split(marker, 1)[1].split("\nPY\n", 1)[0]
        payload = b"\xa5" * 0x200000
        for variant, image in (
            ("standard", "linux-direct-elf4"),
            ("cache-native-fixed", "linux-direct-elf4-native-fixed-cache"),
        ):
            for kind in ("valid", "short", "long", "missing", "symlink", "fifo", "directory"):
                with self.subTest(variant=variant, kind=kind), tempfile.TemporaryDirectory() as tmp:
                    out = Path(tmp)
                    binary = out / (image + ".bin")
                    receipt = out / ("SHA256SUMS.linux-direct.txt" if variant == "standard"
                                     else f"SHA256SUMS.{image}.txt")
                    if kind == "valid":
                        binary.write_bytes(payload)
                    elif kind == "short":
                        binary.write_bytes(payload[:-1])
                    elif kind == "long":
                        binary.write_bytes(payload + b"x")
                    elif kind == "symlink":
                        target = out / "target.bin"
                        target.write_bytes(payload)
                        binary.symlink_to(target)
                    elif kind == "fifo":
                        os.mkfifo(binary)
                    elif kind == "directory":
                        binary.mkdir()
                    result = subprocess.run(
                        [sys.executable, "-c", code, tmp, image, variant],
                        capture_output=True, timeout=15, check=False,
                    )
                    if kind == "valid":
                        self.assertEqual(result.returncode, 0, result.stderr)
                        prefix = "" if variant == "standard" else f"variant {variant}\n"
                        self.assertEqual(receipt.read_text(encoding="ascii"),
                                         f"{prefix}image-bytes {len(payload)}\n"
                                         f"image-sha256 {sha256(payload).hexdigest()}\n")
                    else:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertFalse(receipt.exists())
                        self.assertNotIn(b"image-sha256", result.stdout)


if __name__ == "__main__":
    unittest.main()
