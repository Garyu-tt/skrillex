#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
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
    # A terminal V1 slot is reserved even when already patched or malformed.
    if len(raw) >= len(SLOT) and raw[-len(SLOT):].startswith(MAGIC):
        raise ValueError("input already contains a V1 trailer")
    padding = -len(raw) % 16
    # Reject before allocating a copy of an oversized direct API input.
    if len(raw) + padding + len(SLOT) > MAX_PAYLOAD:
        raise ValueError("launcher exceeds Exoboot payload limit")
    return raw + bytes(padding) + SLOT

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path, help="new output file; existing files are never replaced")
    a = p.parse_args()
    try:
        same_path = a.raw.resolve() == a.output.resolve()
    except (OSError, RuntimeError) as e:
        p.error(f"cannot inspect launcher paths: {e}")
    if same_path:
        p.error("input and output must differ")
    try:
        expected = a.raw.stat()
        if not stat.S_ISREG(expected.st_mode):
            raise OSError("expected a regular input file")
        # On POSIX do not wait for a pipe if the path changed after stat.
        flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0)
        fd = os.open(a.raw, flags)
        try:
            actual = os.fstat(fd)
            if (not stat.S_ISREG(actual.st_mode) or
                    (actual.st_dev, actual.st_ino) != (expected.st_dev, expected.st_ino)):
                raise OSError("input changed before it could be opened")
            limit = MAX_PAYLOAD - len(SLOT) + 1
            with os.fdopen(fd, "rb", closefd=False) as source:
                raw = source.read(limit)
            # Detect observable in-place mutation and incomplete bounded reads.
            # This is not a guarantee of an atomic filesystem snapshot.
            final = os.fstat(fd)
            if (len(raw) != min(actual.st_size, limit) or
                    (final.st_size, final.st_mtime_ns, final.st_ctime_ns) !=
                    (actual.st_size, actual.st_mtime_ns, actual.st_ctime_ns)):
                raise OSError("input changed during read")
        finally:
            os.close(fd)
        result = pack(raw)
        with a.output.open("xb") as output:
            if output.write(result) != len(result):
                raise OSError("short write of packed launcher")
    except FileExistsError:
        p.error("output already exists; choose a new output file")
    except (ValueError, OSError) as e:
        p.error(str(e))

if __name__ == "__main__":
    main()
