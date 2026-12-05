"""Run with the built efi-host and exported page-lifecycle PE as arguments."""
import os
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
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True, timeout=10)
            assert result.returncode == status, result
            assert message in result.stdout + result.stderr, result

        probe.write_bytes(image)
        check(0, "EFI return 0x0")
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

        if hasattr(os, "mkfifo"):
            probe.unlink()
            os.mkfifo(probe)
            check(2, "EFI input must be a regular file")
            probe.unlink()
            target = Path(directory) / "pipe"
            os.mkfifo(target)
            probe.symlink_to(target)
            check(2, "EFI input must be a regular file")
            probe.unlink()
            probe.mkdir()
            check(2, "EFI input must be a regular file")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
