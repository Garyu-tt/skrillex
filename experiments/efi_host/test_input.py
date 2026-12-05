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
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True, timeout=30)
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
        # On-disk input and guest image budgets are independent, inclusive limits.
        cap = 64 * 1024 * 1024
        for length in (cap - 1, cap, cap + 1):
            with probe.open("wb") as out:
                out.write(image)
                out.truncate(length)
            if length <= cap:
                check(0, "EFI return 0x0")
            else:
                check(2, "EFI file exceeds")
            assert probe.stat().st_size == length
        with probe.open("wb") as out:
            out.write(enlarged)
            out.truncate(cap)
        check(2, "SizeOfImage=12288 exceeds image budget=8192")
        assert probe.stat().st_size == cap
        probe.write_bytes(image)
        check(0, "EFI return 0x0")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
