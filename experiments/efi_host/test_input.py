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

        def check(status, message, limit=40):
            result = subprocess.run([runner, str(limit), probe], capture_output=True,
                                    text=True, timeout=30)
            output = result.stdout + result.stderr
            assert result.returncode == status, result
            assert message in output, result
            if status:
                assert "EFI return" not in output, result

        # The fixed page-lifecycle fixture occupies the entire 8 KiB image
        # budget at a 40 KiB RAM limit. Budget equality is allowed; malformed
        # sizes within the budget must still be rejected by the PE loader.
        assert struct.unpack_from("<I", image, pe + 24 + 56)[0] == 8192
        probe.write_bytes(image)
        check(0, "EFI return 0x0")
        check(0, "EFI return 0x0", limit=41)
        for declared in (0, 8191):
            malformed = bytearray(image)
            struct.pack_into("<I", malformed, pe + 24 + 56, declared)
            probe.write_bytes(malformed)
            check(2, "EFI PE loader: invalid PE image")
        malformed = bytearray(image)
        struct.pack_into("<I", malformed, pe + 24 + 56, 8193)
        probe.write_bytes(malformed)
        check(2, "SizeOfImage=8193 exceeds image budget=8192")
        check(2, "EFI PE loader: invalid PE image", limit=41)
        struct.pack_into("<I", malformed, pe + 24 + 56, 0xffffffff)
        probe.write_bytes(malformed)
        check(2, "SizeOfImage=4294967295 exceeds image budget=8192")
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
        probe.write_bytes(image)
        check(0, "EFI return 0x0")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
