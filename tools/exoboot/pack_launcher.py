#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reserve the Exoboot V1 initialized trailer in an already linked raw launcher.

This utility cannot turn a guest ISO, NRO, or ARM64 program into an ARM7
launcher. The caller must link an appropriate BPMP first stage and locate
the final trailer by its own linker contract.
"""
import argparse
import os
import stat
from pathlib import Path

MAGIC = b"SKRHAND1" + (1).to_bytes(4, "little")
SLOT = MAGIC + bytes(132)
MAX_PAYLOAD = 0x30000

def pack(raw: bytes) -> bytes:
    if not raw or raw.startswith((b"\x7fELF", b"MZ")) or raw[16:20] == b"NRO0":
        raise ValueError("expected an already linked raw BPMP first stage")
    if raw.endswith(SLOT):
        raise ValueError("input already contains a blank V1 trailer")
    result = raw + bytes(-len(raw) % 16) + SLOT
    if len(result) > MAX_PAYLOAD:
        raise ValueError("launcher exceeds Exoboot payload limit")
    return result

def open_raw(path, flags):
    # A FIFO substituted after stat must not block the POSIX reader.
    return os.open(path, flags | getattr(os, "O_NONBLOCK", 0))

def read_raw(path: Path) -> bytes:
    before = path.stat()
    if not stat.S_ISREG(before.st_mode):
        raise OSError("expected a regular input file")
    # One extra byte detects an oversized input without reading the whole file.
    with open(path, "rb", opener=open_raw) as stream:
        opened = os.fstat(stream.fileno())
        if not stat.S_ISREG(opened.st_mode):
            raise OSError("expected a regular input file")
        if (before.st_dev, before.st_ino) != (opened.st_dev, opened.st_ino):
            raise OSError("input file changed before opening")
        raw = stream.read(MAX_PAYLOAD - len(SLOT) + 1)
    if len(raw) > MAX_PAYLOAD - len(SLOT):
        raise ValueError("launcher exceeds Exoboot payload limit")
    return raw

def write_packed(path: Path, payload: bytes) -> None:
    # Check the opened descriptor before truncating an existing output. This
    # preserves regular-file aliases, not a general concurrent-path guarantee.
    try:
        expected = path.stat()
    except FileNotFoundError:
        if path.is_symlink():
            raise OSError("dangling output symlink")
        expected = None
    else:
        if not stat.S_ISREG(expected.st_mode):
            raise OSError("expected a regular output file")
    flags = os.O_WRONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0)
    if expected is None:
        flags |= os.O_CREAT | os.O_EXCL
    fd = os.open(path, flags, 0o666)
    try:
        actual = os.fstat(fd)
        if not stat.S_ISREG(actual.st_mode):
            raise OSError("expected a regular output file")
        if expected is not None and os.name != "nt" and not os.path.samestat(expected, actual):
            raise OSError("output file changed before opening")
        os.ftruncate(fd, 0)
        with os.fdopen(fd, "wb", closefd=False) as stream:
            if stream.write(payload) != len(payload):
                raise OSError("short output write")
    finally:
        os.close(fd)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    try:
        if (a.raw.resolve() == a.output.resolve() or
                (a.raw.exists() and a.output.exists() and a.raw.samefile(a.output))):
            p.error("input and output must differ")
    except (OSError, RuntimeError) as e:
        p.error(f"cannot inspect launcher paths: {e}")
    try:
        payload = pack(read_raw(a.raw))
    except OSError as e:
        p.error(f"cannot read raw launcher: {e}")
    except ValueError as e:
        p.error(str(e))
    try:
        write_packed(a.output, payload)
    except OSError as e:
        p.error(f"cannot write packed launcher: {e}")

if __name__ == "__main__":
    main()
