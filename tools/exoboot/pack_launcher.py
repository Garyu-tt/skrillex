#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reserve the Exoboot V1 initialized trailer in an already linked raw launcher.

This utility cannot turn a guest ISO, NRO, or ARM64 program into an ARM7
launcher. The caller must link an appropriate BPMP first stage and locate
the final trailer by its own linker contract.
"""
import argparse
import stat
from pathlib import Path

MAGIC = b"SKRHAND1" + (1).to_bytes(4, "little")
SLOT = MAGIC + bytes(132)
MAX_PAYLOAD = 0x30000

def pack(raw: bytes) -> bytes:
    if not raw or raw.startswith((b"\x7fELF", b"MZ")) or raw[16:20] == b"NRO0":
        raise ValueError("expected an already linked raw BPMP first stage")
    # Reject a second terminal V1 slot, including populated or malformed slots.
    if len(raw) >= len(SLOT) and raw[-len(SLOT):].startswith(MAGIC):
        raise ValueError("input already contains a V1 trailer")
    padding = -len(raw) % 16
    if len(raw) + padding + len(SLOT) > MAX_PAYLOAD:
        raise ValueError("launcher exceeds Exoboot payload limit")
    return raw + bytes(padding) + SLOT

def read_raw(path: Path) -> bytes:
    # Stable local paths only; this is not a concurrent path-replacement guard.
    if not stat.S_ISREG(path.stat().st_mode):
        raise OSError("expected a regular input file")
    # One extra byte detects an oversized input without reading the whole file.
    with path.open("rb") as stream:
        raw = stream.read(MAX_PAYLOAD - len(SLOT) + 1)
    if len(raw) > MAX_PAYLOAD - len(SLOT):
        raise ValueError("launcher exceeds Exoboot payload limit")
    return raw

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    try:
        if a.raw.resolve() == a.output.resolve():
            raise ValueError("input and output must differ")
        # resolve() detects symlinks, but not two hard links to one file.
        try:
            same_file = a.raw.samefile(a.output)
        except FileNotFoundError:
            same_file = False
        if same_file:
            raise ValueError("input and output must differ")
    except (OSError, RuntimeError) as e:
        p.error(f"cannot inspect launcher paths: {e}")
    except ValueError as e:
        p.error(str(e))
    try:
        payload = pack(read_raw(a.raw))
    except OSError as e:
        p.error(f"cannot read raw launcher: {e}")
    except ValueError as e:
        p.error(str(e))
    try:
        try:
            mode = a.output.stat().st_mode
        except FileNotFoundError:
            if a.output.is_symlink():
                raise OSError("dangling output symlink")
            pass  # A new output file is supported.
        else:
            if not stat.S_ISREG(mode):
                raise OSError("expected a regular output file")
        if a.output.write_bytes(payload) != len(payload):
            raise OSError("short write of packed launcher")
    except OSError as e:
        p.error(f"cannot write packed launcher: {e}")

if __name__ == "__main__":
    main()
