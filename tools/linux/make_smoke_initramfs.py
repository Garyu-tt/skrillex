#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate a small x86-64 Linux initramfs that proves /init ran."""
import argparse
import base64
import hashlib
import gzip
import io
from pathlib import Path
import struct
import stat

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


def make_archive(init):
    return b"".join((
        newc_entry("dev", 1, 0o40755, nlink=2),
        newc_entry("dev/console", 2, 0o20600, rmajor=5, rminor=1),
        newc_entry("init", 3, 0o100755, init),
        newc_entry("TRAILER!!!", 0, 0),
    ))


def make_initramfs(init):
    archive = make_archive(init)
    compressed = io.BytesIO()
    with gzip.GzipFile(filename="", fileobj=compressed, mode="wb", mtime=0) as stream:
        stream.write(archive)
    return compressed.getvalue()


# The Profile14/15 wire contract pins compressed bytes, not just CPIO contents.
# gzip with mtime=0 is deterministic only within a compatible deflate implementation.
# Preserve the previously qualified stream and verify it against the current source.
PINNED_PROFILE14_SHA256 = "1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40"
_PINNED_PROFILE14 = (
    "H4sIAAAAAAAC/zMwNzA3MDSAADBtYpiaYoAdGBmQB0xgjJTUMgYGBgNkO8FmGhla"
    "4NJrSKQdpmjqk5Hs1E/OzyvOz0lFt9sYRFjg9i+q3YbGRiS6xSAzL7OEgaHe1ceNi"
    "ZGRAQaYGOwYwDxGBzDfgQETODBYMMB0gGhWNFlk2giqEEYzCDAMKrAD5K79IMKj1x"
    "Tktl2CQIKfdYcSmHr9Pdg7yNPHxzUi3tPPMyTe35sLLZ4IAUMy02USjBES5Ojp4x"
    "qkqKgIcjAA0f1mWBQDAAA="
)


def make_pinned_profile14_initramfs(init):
    pinned = base64.b64decode(_PINNED_PROFILE14, validate=True)
    if len(pinned) != 209 or hashlib.sha256(pinned).hexdigest() != PINNED_PROFILE14_SHA256:
        raise ValueError("Pinned Profile14/15 initramfs identity mismatch")
    if gzip.decompress(pinned) != make_archive(init):
        raise ValueError("Pinned Profile14/15 initramfs differs from current CPIO source")
    return pinned


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--init-elf", type=Path, help="optionally emit the same /init as an ELF file")
    parser.add_argument("--pinned-profile14", action="store_true",
                        help="emit the exact qualified Profile14/15 archive")
    args = parser.parse_args()
    if args.init_elf:
        same_output = args.init_elf.resolve() == args.output.resolve()
        if not same_output:
            try:
                same_output = args.init_elf.samefile(args.output)
            except FileNotFoundError:
                pass  # Distinct paths may not exist yet.
        if same_output:
            parser.error("output and --init-elf must be different files")
    # Reject existing nonregular destinations before either output is modified.
    # This is a preflight, not an atomic two-file transaction.
    for output in (args.output, args.init_elf):
        if output is None:
            continue
        try:
            mode = output.stat().st_mode
        except FileNotFoundError:
            continue  # New files and distinct dangling symlinks remain supported.
        if stat.S_ISDIR(mode):
            parser.error(f"output destination must not be a directory: {output}")
        if not stat.S_ISREG(mode):
            parser.error(f"output destination must be a regular file: {output}")
    init = make_init()
    archive = (make_pinned_profile14_initramfs(init) if args.pinned_profile14
               else make_initramfs(init))
    args.output.write_bytes(archive)
    if args.init_elf:
        args.init_elf.write_bytes(init)


if __name__ == "__main__":
    main()
