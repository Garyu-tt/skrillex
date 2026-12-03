"""Run with the same two package files as debian_grub_preflight.py."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from debian_grub_preflight import SECTIONS, check_layout


def main(image, ca):
    data = bytearray(image.read_bytes())
    check_layout(data)
    table = 128 + 24 + 240
    for index, (name, start, _) in enumerate(SECTIONS):
        overlap = data.copy()
        struct.pack_into("<I", overlap, table+40*index+20, start-8)
        try:
            check_layout(overlap)
        except ValueError as error:
            assert name.decode() in str(error)
        else:
            raise AssertionError("overlapping file range accepted")
    trailer = data.copy()
    struct.pack_into("<I", trailer, 128+24+144, 0x28eff8)
    try:
        check_layout(trailer)
    except ValueError as error:
        assert "certificate table" in str(error)
    else:
        raise AssertionError("certificate overlap accepted")
    tool = Path(__file__).with_name("debian_grub_preflight.py")
    subprocess.run([sys.executable, tool, image, ca], check=True, timeout=20)
    with tempfile.TemporaryDirectory() as temp:
        damaged = Path(temp) / "changed.efi"
        data[0x1000] ^= 1
        damaged.write_bytes(data)
        result = subprocess.run([sys.executable, tool, damaged, ca], timeout=20,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(result.stdout, end="")
        assert result.returncode == 1 and "Signature verification failed" in result.stdout
        assert "Preflight passed" not in result.stdout


if __name__ == "__main__":
    main(*(Path(arg) for arg in sys.argv[1:]))
