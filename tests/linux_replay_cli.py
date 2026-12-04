#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real replay CLI with a synthetic header and guest serial code."""
import pathlib
import struct
import subprocess
import sys
import tempfile

def image(long_rep=False):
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
    code = bytes.fromhex("ba f8 03 00 00 8b 86 28 02 00 00 8a 00 ee "
                         "8b 86 18 02 00 00 8a 00 ee f4")
    if long_rep:
        # 3073 STOSB elements span three internal yields; emit every byte.
        code = bytes.fromhex("b9 01 0c 00 00 bf 00 00 20 00 b0 5a f3 aa "
                             "ba f8 03 00 00 bf 00 00 20 00 b9 01 0c 00 00 "
                             "8a 07 ee ff c7 ff c9 75 f7") + code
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
        assert b"checkpoint-v1" not in run.stderr
        args = command + [str(kernel), str(initrd), "32", "100", mode]
        reports = []
        for _ in range(2):
            traced = subprocess.run(args + ["--checkpoint"], capture_output=True, timeout=30)
            assert traced.returncode == 3 and traced.stdout == run.stdout, traced
            assert traced.stderr.startswith(run.stderr), traced.stderr
            report = traced.stderr[len(run.stderr):]
            assert report.startswith(b"checkpoint-v1 ram-bytes=33554432 ram-fnv1a="), report
            assert b" halted=1 " in report and report.endswith(b" pci=absent\n"), report
            reports.append(report)
        assert reports[0] == reports[1], reports
        initrd.write_bytes(b"J")
        changed = subprocess.run(args + ["--checkpoint"], capture_output=True, timeout=30)
        assert changed.returncode == 3 and changed.stdout == b"cJ", changed
        assert changed.stderr.split(b"ram-fnv1a=", 1)[1].split(b" ", 1)[0] != \
               reports[0].split(b"ram-fnv1a=", 1)[1].split(b" ", 1)[0], changed.stderr
        initrd.write_bytes(b"I")
        kernel.write_bytes(image(long_rep=True))
        repeated = subprocess.run(command + [str(kernel), str(initrd), "32", "20000", mode],
                                  capture_output=True, timeout=30)
        assert repeated.returncode == 3 and repeated.stdout == b"Z" * 3073 + b"cI", repeated
        assert b"stop=guest halted until an eligible interrupt" in repeated.stderr, repeated
        limited = subprocess.run(command + [str(kernel), str(initrd), "32", "4", mode],
                                 capture_output=True, timeout=30)
        assert limited.returncode == 3 and not limited.stdout, limited
        assert b"retired=4 " in limited.stderr and b"rcx=0000000000000000" in limited.stderr, limited
        unknown = image()
        unknown[3072:3075] = bytes.fromhex("49 0f 0b")
        kernel.write_bytes(unknown)
        stopped = subprocess.run(command + [str(kernel), str(initrd), "32", "100", mode],
                                 capture_output=True, timeout=30)
        assert stopped.returncode == 3 and not stopped.stdout, stopped
        assert b"stop=unsupported guest instruction" in stopped.stderr, stopped
        assert b"guest-bytes=490f0b" in stopped.stderr, stopped
        kernel.write_bytes(b"invalid")
        reject = subprocess.run(command + [str(kernel), str(initrd), "32", "100", mode],
                                capture_output=True, timeout=30)
        assert reject.returncode == 2 and not reject.stdout, reject
    print("Direct bzImage entry, boot_params, initrd, COM1, HLT and rejection: PASS")

if __name__ == "__main__":
    main()
