"""Run with the built efi-host and exported page-lifecycle PE as arguments."""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def main(runner, control):
    image = control.read_bytes()
    pe = struct.unpack_from("<I", image, 60)[0]
    with tempfile.TemporaryDirectory() as directory:
        probe = Path(directory) / "input.efi"

        def check(status, message):
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True)
            assert result.returncode == status, result
            assert message in result.stdout + result.stderr, result

        # Reject invalid RAM arguments before opening the nonexistent fixture.
        for limit in ("", "39", "65569", "-40", "+40", " 40", "40 ",
                      "\t40", "40\n", "0x28", "40.0", "4e1",
                      "-18446744073709551576", "-4294967256",
                      "18446744073709551616", "9" * 80):
            result = subprocess.run([runner, limit, probe], capture_output=True,
                                    text=True, timeout=10)
            assert result.returncode == 2, result
            assert "EFI RAM limit must be" in result.stderr, result
            assert not result.stdout, result
            assert not probe.exists()

        probe.write_bytes(image)
        check(0, "EFI return 0x0")
        for limit in ("00040", "41", "65568"):
            result = subprocess.run([runner, limit, probe], capture_output=True,
                                    text=True, timeout=10)
            assert result.returncode == 0, result
            assert "EFI return 0x0" in result.stdout, result
        probe.write_bytes(image + bytes(512))
        check(0, "EFI return 0x0")
        enlarged = bytearray(image)
        struct.pack_into("<I", enlarged, pe + 24 + 56, 12288)
        probe.write_bytes(enlarged)
        check(2, "SizeOfImage=12288 exceeds image budget=8192")
        probe.write_bytes(image[:pe + 24 + 58])
        check(2, "invalid EFI PE32+ header")
        with probe.open("wb") as out:
            out.truncate(64 * 1024 * 1024 + 1)
        check(2, "EFI file exceeds")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
