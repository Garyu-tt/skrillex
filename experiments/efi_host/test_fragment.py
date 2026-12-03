"""Run with the fragment runner, original runner and exported synthetic EFI page probe."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

def main(fragment, original, control):
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        subprocess.run(["as", "--64", "-o", root/"obj", Path(__file__).with_name("fragment_read.S")], check=True)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root/"obj", root/"code"], check=True)
        code = (root/"code").read_bytes()
        image = bytearray(control.read_bytes())
        pe, = struct.unpack_from("<I", image, 60)
        section = pe + 24 + 240
        size, offset = struct.unpack_from("<II", image, section+16)
        assert len(code) <= size and offset+size == len(image) == 1024
        struct.pack_into("<I", image, section+8, len(code))
        image[offset:] = code.ljust(size, bytes(1))
        probe = root/"fragment.efi"
        probe.write_bytes(image)
        for runner, status in ((fragment, 0), (original, 1)):
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True, timeout=10)
            print(runner, result.stdout, end="")
            if result.returncode != status or f"EFI return 0x{status:x}," not in result.stdout:
                raise RuntimeError((result.returncode, result.stdout, result.stderr))

if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
