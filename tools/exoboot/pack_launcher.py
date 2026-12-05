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

def read_raw(path: Path) -> bytes:
    # Open without waiting on a FIFO, then check the opened descriptor rather
    # than a pathname that may have been replaced. Regular symlinks still work.
    flags = os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0)
    fd = os.open(path, flags)
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise ValueError("raw launcher must be a regular file")
        # One extra byte detects an oversized input without reading all of it.
        limit = MAX_PAYLOAD - len(SLOT) + 1
        raw = bytearray()
        while len(raw) < limit:
            chunk = os.read(fd, limit - len(raw))
            if not chunk:
                break
            raw.extend(chunk)
        if len(raw) == limit:
            raise ValueError("launcher exceeds Exoboot payload limit")
        return bytes(raw)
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
        a.output.write_bytes(payload)
    except OSError as e:
        p.error(f"cannot write packed launcher: {e}")

if __name__ == "__main__":
    main()
