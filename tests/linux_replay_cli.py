#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real replay CLI with a synthetic header and guest serial code."""
import pathlib
import struct
import subprocess
import sys
import tempfile

def image(code=None):
    data = bytearray(4096)
    def put(offset, fmt, value):
        struct.pack_into("<" + fmt, data, offset, value)
    data[0x1f1] = 4
    put(0x1f4, "I", 96)
    put(0x1fe, "H", 0xaa55)
    data[0x200:0x206] = b"\xeb\x6aHdrS"
    put(0x206, "H", 0x20f)
    data[0x211] = 1
    put(0x22c, "I", 0x7fffffff)
    put(0x230, "I", 0x200000)
    data[0x234] = 1
    put(0x236, "H", 1)
    put(0x258, "Q", 0x1000000)
    put(0x260, "I", 0x200000)
    # Read command-line and initrd physical addresses from boot_params in RSI.
    # Emit their first bytes through COM1, then HLT. No Linux success marker.
    if code is None:
        code = bytes.fromhex("ba f8 03 00 00 8b 86 28 02 00 00 8a 00 ee "
                             "8b 86 18 02 00 00 8a 00 ee f4")
    data[3072:3072 + len(code)] = code
    return data

def main():
    mode = "native" if sys.argv[-1] == "--native" else "reference"
    command = sys.argv[1:-1] if mode == "native" else sys.argv[1:]
    assert command
    with tempfile.TemporaryDirectory() as temp:
        kernel = pathlib.Path(temp) / "synthetic"
        initrd = pathlib.Path(temp) / "initrd"
        kernel.write_bytes(image())
        initrd.write_bytes(b"I")
        run = subprocess.run(command + [str(kernel), str(initrd), "32", "100", mode],
                             capture_output=True, timeout=30)
        assert run.returncode == 3, run.stderr
        assert run.stdout == b"cI", (run.stdout, run.stderr)
        assert b"stop=guest halted until an eligible interrupt" in run.stderr, run.stderr
        # Zeroed RAM at 2 MiB. Fill 8192 bytes in a single guest
        # instruction, then output the last byte only after it completes.
        fill = bytes.fromhex("bf 00 00 20 00 b9 00 20 00 00 b0 58 fc f3 aa "
                             "bf 00 00 20 00 8a 87 ff 1f 00 00 ba f8 03 00 00 ee f4")
        kernel.write_bytes(image(fill))
        rep = subprocess.run(command + [str(kernel), "-", "32", "24", mode],
                             capture_output=True, timeout=30)
        assert rep.returncode == 3 and rep.stdout == b"X", (rep.stdout, rep.stderr)
        assert b"guest halted until an eligible interrupt" in rep.stderr, rep.stderr
        assert b"retired=10 " in rep.stderr, rep.stderr
        assert b"slices=8" in rep.stderr, rep.stderr
        budget = subprocess.run(command + [str(kernel), "-", "32", "4", mode],
                                capture_output=True, timeout=30)
        assert budget.returncode == 3 and not budget.stdout, budget
        assert b"guest instruction budget exhausted" in budget.stderr, budget.stderr
        assert b"retired=4 " in budget.stderr and b"slices=1" in budget.stderr, budget.stderr
        too_long = bytearray(fill)
        struct.pack_into("<I", too_long, 6, 4_195_328)
        kernel.write_bytes(image(too_long))
        capped = subprocess.run(command + [str(kernel), "-", "32", "24", mode],
                                capture_output=True, timeout=90)
        assert capped.returncode == 3 and not capped.stdout, capped
        assert b"stop=replay work slice cap reached" in capped.stderr, capped.stderr
        assert b"retired=4 " in capped.stderr and b"slices=4096" in capped.stderr, capped.stderr
        kernel.write_bytes(b"invalid")
        reject = subprocess.run(command + [str(kernel), str(initrd), "32", "100", mode],
                                capture_output=True, timeout=30)
        assert reject.returncode == 2 and not reject.stdout, reject
    print("Direct bzImage entry, boot_params, initrd, COM1, HLT, REP limits and rejection: PASS")

if __name__ == "__main__":
    main()
