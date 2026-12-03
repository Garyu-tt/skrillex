"""Linux host reference for a detached Authenticode signature on the fixed EFI probe."""
import argparse
import fcntl
import os
from pathlib import Path
import struct
import subprocess
import sys

MAX_FILE = 1024  # Fixed 512-byte headers and one 512-byte section.


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("certificate", type=Path)
    parser.add_argument("signature", type=Path)
    parser.add_argument("image", type=Path)
    args = parser.parse_args()
    with args.image.open("rb") as source:
        image = source.read(MAX_FILE + 1)
    if len(image) != MAX_FILE or image[:2] != b"MZ":
        return 2
    pe = int.from_bytes(image[60:64], "little")
    opt = pe + 24
    section = opt + 240
    if (pe < 64 or section + 40 > 512 or image[pe:pe+4] != b"PE\0\0"
            or struct.unpack_from("<HH", image, pe+4) != (0x8664, 1)
            or struct.unpack_from("<H", image, pe+20)[0] != 240
            or struct.unpack_from("<H", image, opt)[0] != 0x20b
            or struct.unpack_from("<II", image, opt+60) != (512, 0)
            or struct.unpack_from("<I", image, opt+108)[0] != 16
            or image[opt+144:opt+152] != bytes(8)
            or struct.unpack_from("<II", image, section+16) != (512, 512)):
        return 2
    fd = os.memfd_create("efi-probe", os.MFD_ALLOW_SEALING | os.MFD_CLOEXEC)
    try:
        if os.write(fd, image) != len(image):
            return 2
        fcntl.fcntl(fd, fcntl.F_ADD_SEALS, fcntl.F_SEAL_WRITE | fcntl.F_SEAL_SHRINK
                    | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL)
        snapshot = f"/proc/self/fd/{fd}"
        check = subprocess.run(["sbverify", "--cert", args.certificate.resolve(),
                                "--detached", args.signature.resolve(), snapshot],
                               pass_fds=(fd,), timeout=10)
        if check.returncode:
            return 1
        runner = Path(__file__).resolve().parents[2] / "build/efi-host"
        return subprocess.run([runner, "40", snapshot], pass_fds=(fd,), timeout=10).returncode
    finally:
        os.close(fd)


if __name__ == "__main__":
    sys.exit(main())
