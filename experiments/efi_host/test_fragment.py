"""Run with the fragment runner, original runner and exported synthetic EFI page probe."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

def main(fragment, original, control, source="fragment_read.S", assembler_opts=(), extra_controls=()):
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        subprocess.run(["as", "--64", *assembler_opts, "-o", root/"obj", Path(__file__).with_name(source)], check=True)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root/"obj", root/"code"], check=True)
        code = (root/"code").read_bytes()
        image = bytearray(control.read_bytes())
        if len(image) != 1024:
            raise ValueError("expected a 1024-byte synthetic EFI control image")
        pe, = struct.unpack_from("<I", image, 60)
        section = pe + 24 + 240
        if section + 40 > 512:
            raise ValueError("synthetic EFI section header must fit before file data")
        size, offset = struct.unpack_from("<II", image, section+16)
        if size != 512 or offset != 512:
            raise ValueError("expected a single 512-byte synthetic EFI file sector")
        if source == "subdir_read.S":
            size = 1024  # Two file sectors within the original single RX page.
            struct.pack_into("<I", image, section+16, size)
            struct.pack_into("<I", image, pe+24+4, size)
        if len(code) > size:
            raise ValueError("assembled EFI probe exceeds the available file sectors")
        struct.pack_into("<I", image, section+8, len(code))
        image[offset:] = code.ljust(size, bytes(1))
        probe = root/"fragment.efi"
        probe.write_bytes(image)
        for runner, status in ((fragment, 0), (original, 1), *((runner, 1) for runner in extra_controls)):
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True, timeout=10)
            print(runner, result.stdout, end="")
            if result.returncode != status or f"EFI return 0x{status:x}," not in result.stdout:
                raise RuntimeError((result.returncode, result.stdout, result.stderr))

if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
