#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys
import tempfile
from linux_replay_cli import image

with tempfile.TemporaryDirectory() as tmp:
    kernel, initrd = (pathlib.Path(tmp) / f for f in ("kernel", "initrd"))
    command = sys.argv[1:] + [str(kernel), str(initrd), "32", "1000", "reference"]

    def run(code, operand):
        program = image()
        program[3072:3072 + len(code)] = code
        kernel.write_bytes(program)
        initrd.write_bytes(operand)
        return subprocess.run(command, capture_output=True, timeout=30)

    def setup(load):
        return bytes.fromhex("db e3 8b 86 18 02 00 00") + bytes((load, 0)) + bytes.fromhex("bf 00 00 20 00")

    output = bytes.fromhex(
        "89 fe ba f8 03 00 00 b9 10 00 00 00 8a 06 ee ff c6 ff c9 75 f7 "
        "8d 77 20 b9 6c 00 00 00 8a 06 ee ff c6 ff c9 75 f7 f4")
    for load, store, src, dst in ((0xd9, 0xd9, "f", "f"), (0xdd, 0xdd, "d", "d"),
                                    (0xd9, 0xdd, "f", "d"), (0xdd, 0xd9, "d", "f")):
        for number in (-0.0, 0.0, -1.5, 65536.125, float("inf"), float("-inf")):
            bits = struct.pack("<" + dst, number)
            code = setup(load) + bytes((store, 0x17, store, 0x5f, 8)) + bytes.fromhex("dd 77 20") + output
            q = run(code, struct.pack("<" + src, number))
            assert q.returncode == 3 and b"guest halted" in q.stderr and len(q.stdout) == 124, q
            padded = bits.ljust(8, b"\x00")
            assert q.stdout[:16] == padded * 2, (src, dst, number, q.stdout[:16].hex())
            assert q.stdout[20:22] == b"\x00\x00" and q.stdout[24:26] == b"\xff\xff"

    # Inexact f64 -> f32 is not advertised as rounded; a second pop from empty also stops.
    q = run(setup(0xdd) + bytes.fromhex("d9 1f f4"), struct.pack("<d", 1.0 + 2.0**-52))
    assert q.returncode == 3 and not q.stdout and b"unsupported guest instruction" in q.stderr, q
    q = run(setup(0xdd) + bytes.fromhex("dd 1f dd 1f f4"), struct.pack("<d", 1.5))
    assert q.returncode == 3 and not q.stdout and b"unsupported guest instruction" in q.stderr, q
    print("x87 FST/FSTP: 24 exact guest cases and two scoped refusals PASS")
