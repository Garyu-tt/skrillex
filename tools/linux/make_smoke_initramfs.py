#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate a small x86-64 Linux initramfs that proves /init ran."""
import argparse
import gzip
import io
from pathlib import Path
import struct

MARKER = b"SKRILLEX_INIT_OK\n"
BASE = 0x400000
CODE_OFFSET = 0x100


def make_init():
    # Linux x86-64 syscall ABI: write(1, marker, length), then pause forever.
    code = bytearray(bytes.fromhex("b8 01 00 00 00 bf 01 00 00 00 48 8d 35 00 00 00 00 ba"))
    code.extend(struct.pack("<I", len(MARKER)))
    code.extend(bytes.fromhex("0f 05 b8 22 00 00 00 0f 05 eb f7"))
    struct.pack_into("<i", code, 13, len(code) - 17)
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    size = CODE_OFFSET + len(code) + len(MARKER)
    elf = struct.pack("<16sHHIQQQIHHHHHH", ident, 2, 62, 1, BASE + CODE_OFFSET,
                      64, 0, 0, 64, 56, 1, 0, 0, 0)
    segment = struct.pack("<IIQQQQQQ", 1, 5, 0, BASE, BASE, size, size, 4096)
    return (elf + segment).ljust(CODE_OFFSET, b"\0") + code + MARKER


def pad4(data):
    return data + bytes(-len(data) % 4)


def newc_entry(name, ino, mode, data=b"", nlink=1, rmajor=0, rminor=0):
    name = name.encode("ascii") + b"\0"
    fields = (ino, mode, 0, 0, nlink, 0, len(data), 0, 0, rmajor, rminor, len(name), 0)
    header = b"070701" + "".join(f"{field:08x}" for field in fields).encode("ascii")
    return pad4(header + name) + pad4(data)


def make_initramfs(init):
    archive = b"".join((
        newc_entry("dev", 1, 0o40755, nlink=2),
        newc_entry("dev/console", 2, 0o20600, rmajor=5, rminor=1),
        newc_entry("init", 3, 0o100755, init),
        newc_entry("TRAILER!!!", 0, 0),
    ))
    compressed = io.BytesIO()
    with gzip.GzipFile(filename="", fileobj=compressed, mode="wb", mtime=0) as stream:
        stream.write(archive)
    return compressed.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--init-elf", type=Path, help="optionally emit the same /init as an ELF file")
    args = parser.parse_args()
    if args.init_elf and args.init_elf.resolve() == args.output.resolve():
        parser.error("output and --init-elf must be different files")
    if (args.init_elf and args.output.exists() and args.init_elf.exists()
            and args.output.samefile(args.init_elf)):
        parser.error("output and --init-elf must not refer to the same file")
    # Reject structurally invalid destinations before writing either artifact.
    # This is not a cross-file transaction: subsequent I/O may still fail.
    for destination in (args.output, args.init_elf):
        if destination is None:
            continue
        if destination.exists() and not destination.is_file():
            parser.error(f"not a regular output file: {destination}")
        # resolve() can erase an absent or non-directory component followed
        # by "..". Validate the path actually passed to write_bytes as well.
        if not destination.parent.is_dir() or not destination.resolve().parent.is_dir():
            parser.error(f"output parent is not a directory: {destination}")
    init = make_init()
    args.output.write_bytes(make_initramfs(init))
    if args.init_elf:
        args.init_elf.write_bytes(init)


if __name__ == "__main__":
    main()
