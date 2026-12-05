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

        # Invalid RAM syntax must fail before attempting to open the input.
        # Exercise unsigned negation on both ILP32 and LP64 hosts.
        for limit in ("", "-40", "+40", " 40", "40 ", "40x", "39", "65569",
                      "99999999999999999999999999",
                      str(-(2**32 - 40)), str(-(2**64 - 40))):
            result = subprocess.run([runner, limit, probe], capture_output=True, text=True)
            assert result.returncode == 2, result
            assert "EFI RAM limit must be" in result.stderr, result
            assert not result.stdout, result
        probe.write_bytes(image)
        check(0, "EFI return 0x0")
        result = subprocess.run([runner, "00040", probe], capture_output=True, text=True)
        assert result.returncode == 0 and "EFI return 0x0" in result.stdout, result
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
