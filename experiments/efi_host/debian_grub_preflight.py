"""Linux host-only preflight for Debian's signed amd64 GRUB 1+2.12+9+deb13u4.

Pass grubx64.efi.signed from grub-efi-amd64-signed and debian-uefi-ca.der
from Debian shim-unsigned 16.1-2~deb13u1. Obtain both from authenticated APT.
"""
import argparse
import errno
import fcntl
import hashlib
import mmap
import os
from pathlib import Path
import ssl
import stat
import struct
import subprocess
import sys


FILE_SIZE = 0x28F5C0
IMAGE_SHA = "970bccf30d50a10b6f8559474a8de0f61218431c0f969a22231f8c8542573565"
CA_SHA = "079646974bce09b1f04da67bd722d1fb0947ae4c4010bccdbba52d5b23cbf1a2"
SECTIONS = (
    (b".text", 0x1000, 0xE000),
    (b".data", 0xE000, 0x1E000),
    (b"mods", 0x1E000, 0x28D000),
    (b".sbat", 0x28D000, 0x28E000),
    (b".reloc", 0x28E000, 0x28F000),
)


def sealed_file(name, data):
    fd = os.memfd_create(name, os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
    try:
        stream = os.fdopen(fd, "w+b")
    except BaseException as error:
        # fdopen may fail before taking ownership, or may already have closed fd.
        # This host-only preflight is single-threaded.
        try:
            os.close(fd)
        except OSError as cleanup:
            if cleanup.errno != errno.EBADF:
                error.add_note(f"memfd cleanup failed: {cleanup}")
        raise
    try:
        stream.write(data)
        stream.flush()
        fcntl.fcntl(stream, fcntl.F_ADD_SEALS, fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                    fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
        stream.seek(0)
        return stream
    except BaseException:
        stream.close()
        raise


def check_layout(image):
    if len(image) != FILE_SIZE or image[:2] != b"MZ":
        raise ValueError("unexpected file size or DOS signature")
    pe, = struct.unpack_from("<I", image, 60)
    if pe != 128 or image[pe:pe+4] != b"PE\0\0":
        raise ValueError("unexpected PE header")
    opt = pe + 24
    if (struct.unpack_from("<HH", image, pe+4) != (0x8664, 5)
            or struct.unpack_from("<H", image, pe+20)[0] != 240
            or struct.unpack_from("<H", image, opt)[0] != 0x20b
            or struct.unpack_from("<H", image, opt+68)[0] != 10
            or struct.unpack_from("<I", image, opt+108)[0] != 16
            or struct.unpack_from("<II", image, opt+56) != (0x28F000, 0x1000)):
        raise ValueError("unexpected AMD64 EFI application layout")
    for index, (name, start, end) in enumerate(SECTIONS):
        entry = opt + 240 + 40*index
        raw_name, virtual_size, rva, size, offset = struct.unpack_from("<8sIIII", image, entry)
        if (raw_name != name.ljust(8,b"\0") or offset != start or offset+size != end
                or rva != start or rva+virtual_size != end):
            raise ValueError(f"unexpected section range for {name.decode()}")
    offset, size = struct.unpack_from("<II", image, opt+144)
    if offset != SECTIONS[-1][2] or offset+size != len(image) or size != 0x5c0:
        raise ValueError("certificate table must be the exact file-only trailer")
    if struct.unpack_from("<IHH", image, offset) != (size, 0x200, 2):
        raise ValueError("unexpected WIN_CERTIFICATE length, revision or type")


def check_profile(map_only, large_arena, first_entry, extended_entry, next_service):
    execution = (first_entry, extended_entry, next_service)
    if sum(execution) > 1 or (any(execution) and (map_only or large_arena)):
        raise ValueError("select one execution or inspection profile")


def read_regular(path, limit):
    # Do not wait for a FIFO writer. Check the opened descriptor, not a
    # pre-open path stat, so replacing a path cannot bypass the type check.
    def opener(name, flags):
        return os.open(name, flags | os.O_NONBLOCK | os.O_NOCTTY)

    with open(path, "rb", opener=opener) as source:
        if not stat.S_ISREG(os.fstat(source.fileno()).st_mode):
            raise ValueError("expected regular input file")
        return source.read(limit)


def preflight(path, anchor, map_only=False, large_arena=False, first_entry=False, extended_entry=False, next_service=False):
    check_profile(map_only, large_arena, first_entry, extended_entry, next_service)
    der = read_regular(anchor, 8193)
    if hashlib.sha256(der).hexdigest() != CA_SHA:
        raise ValueError("unexpected Debian CA")
    data = read_regular(path, FILE_SIZE+1)
    if len(data) != FILE_SIZE:
        raise ValueError("unexpected Debian GRUB file size")
    with sealed_file("debian-grub", data) as snapshot, sealed_file(
            "debian-ca", ssl.DER_cert_to_PEM_cert(der).encode("ascii")) as cert:
        with mmap.mmap(snapshot.fileno(), 0, access=mmap.ACCESS_READ) as image:
            check_layout(image)
            subprocess.run(["sbverify", "--cert", f"/proc/self/fd/{cert.fileno()}",
                            f"/proc/self/fd/{snapshot.fileno()}"],
                           pass_fds=(cert.fileno(), snapshot.fileno()), check=True, timeout=15)
            if hashlib.sha256(image).hexdigest() != IMAGE_SHA:
                raise ValueError("unexpected Debian GRUB digest")
            if map_only or large_arena or first_entry or extended_entry or next_service:
                tool = Path(__file__).resolve().parents[2] / "build/debian-grub-map"
                if first_entry or extended_entry or next_service:
                    tool = tool.with_name("debian-grub-entry")
                command = [tool, str(snapshot.fileno())]
                if next_service:
                    command.append("--next-service")
                elif extended_entry:
                    command.append("--extended-entry")
                elif large_arena or first_entry:
                    command.append("--large-arena")
                subprocess.run(command, pass_fds=(snapshot.fileno(),),
                               check=True, timeout=15)
    for name, start, end in SECTIONS:
        print(f"{name.decode()} [{start:#x}, {end:#x})")
    print(f"WIN_CERTIFICATE [0x28f000, {FILE_SIZE:#x}) file-only")
    print(f"Preflight passed: {IMAGE_SHA}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("debian_ca_der", type=Path)
    parser.add_argument("--map-only", action="store_true",
                        help="construct and probe the physical image map; requires make build/debian-grub-map")
    parser.add_argument("--large-arena", action="store_true", help="inspect with an independently backed 8208-page arena")
    parser.add_argument("--first-entry", action="store_true", help="trace at most 128 reference steps on the verified snapshot")
    parser.add_argument("--extended-entry", action="store_true",
                        help="trace at most 1024 reference steps to the next unsupported service")
    parser.add_argument("--next-service", action="store_true",
                        help="trace at most 4096 reference steps with the same verified lab services")
    args = parser.parse_args()
    try:
        check_profile(args.map_only, args.large_arena, args.first_entry, args.extended_entry, args.next_service)
    except ValueError as error:
        parser.error(str(error))
    try:
        preflight(args.image, args.debian_ca_der, args.map_only, args.large_arena, args.first_entry, args.extended_entry, args.next_service)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"Preflight rejected: {error}")
