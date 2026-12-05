"""Run with the fragment runner, original runner and exported synthetic EFI page probe."""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

def assert_expected_return(result, status):
    markers = [line for line in result.stdout.splitlines() if line.startswith("EFI return ")]
    expected = (rf"EFI return 0x{status:x}, AllocatePages=[0-9]+ FreePages=[0-9]+ "
                r"GetMemoryMap=[0-9]+ key=[0-9]+")
    if (result.returncode != status or len(markers) != 1 or
            re.fullmatch(expected, markers[0]) is None):
        raise RuntimeError((result.returncode, result.stdout, result.stderr))

def main(fragment, original, control, source="fragment_read.S", assembler_opts=(), extra_controls=()):
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        subprocess.run(["as", "--64", *assembler_opts, "-o", root/"obj", Path(__file__).with_name(source)], check=True)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root/"obj", root/"code"], check=True)
        code = (root/"code").read_bytes()
        image = bytearray(control.read_bytes())
        pe, = struct.unpack_from("<I", image, 60)
        section = pe + 24 + 240
        size, offset = struct.unpack_from("<II", image, section+16)
        assert size == offset == 512 and len(image) == 1024
        if source == "subdir_read.S":
            size = 1024  # Two file sectors within the original single RX page.
            struct.pack_into("<I", image, section+16, size)
            struct.pack_into("<I", image, pe+24+4, size)
        assert len(code) <= size
        struct.pack_into("<I", image, section+8, len(code))
        image[offset:] = code.ljust(size, bytes(1))
        probe = root/"fragment.efi"
        probe.write_bytes(image)
        for runner, status in ((fragment, 0), (original, 1), *((runner, 1) for runner in extra_controls)):
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True, timeout=10)
            print(runner, result.stdout, end="")
            assert_expected_return(result, status)

if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
