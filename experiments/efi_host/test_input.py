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
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True,
                                    timeout=30)
            assert result.returncode == status, result
            assert message in result.stdout + result.stderr, result
            if status != 0:
                assert "EFI return" not in result.stdout + result.stderr, result

        def header_change(offset, fmt, value):
            changed = bytearray(image)
            struct.pack_into(fmt, changed, offset, value)
            return changed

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
        # Exercise each preflight guard with a fresh copy of the known-good image.
        for cut in (0, 63):
            probe.write_bytes(image[:cut])
            check(2, "truncated DOS header")
        for offset in (0, 63, len(image) - 23, len(image), len(image) + 1, 0xffffffff):
            probe.write_bytes(header_change(60, "<I", offset))
            check(2, "invalid EFI PE32+ header")
        for offset, fmt, value in (
            (0, "<H", 0), (pe, "<I", 0), (pe + 20, "<H", 59),
            (pe + 20, "<H", len(image) - pe - 24 + 1), (pe + 24, "<H", 0x10b),
        ):
            probe.write_bytes(header_change(offset, fmt, value))
            check(2, "invalid EFI PE32+ header")
        # These pass the allocation preflight but must fail the full PE loader.
        for offset, fmt, value in ((pe + 4, "<H", 0), (pe + 20, "<H", 60)):
            probe.write_bytes(header_change(offset, fmt, value))
            check(2, "EFI PE loader:")
        probe.write_bytes(image)
        check(0, "EFI return 0x0")
        with probe.open("wb") as out:
            out.truncate(64 * 1024 * 1024 + 1)
        check(2, "EFI file exceeds")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
