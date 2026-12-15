#!/usr/bin/env python3
"""Run audited float-load vectors in a synthetic long-mode guest."""
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image

oracle = pathlib.Path(sys.argv[1]).read_bytes()
assert len(oracle) == 140
with tempfile.TemporaryDirectory() as tmp:
    kernel = pathlib.Path(tmp) / "kernel"
    initrd = pathlib.Path(tmp) / "initrd"
    command = sys.argv[2:] + [str(kernel), str(initrd), "32", "1000", "reference"]

    def run(op, value, width):
        program = image()
        code = (bytes.fromhex("db e3 8b 86 18 02 00 00") + bytes((op, 0))
                + bytes.fromhex("bf 00 00 20 00 dd 37 89 fe ba f8 03 00 00 b9 6c 00 00 00 "
                                "8a 06 ee ff c6 ff c9 75 f7 f4"))
        program[3072:3072 + len(code)] = code
        kernel.write_bytes(program)
        initrd.write_bytes(value.to_bytes(width, "little"))
        return subprocess.run(command, capture_output=True, timeout=30)

    groups = (
        (0xd9, 4, (0, 0x80000000, 0x3f800000, 0xbfc00000, 0x00800000, 0x7f7fffff, 0x7f800000)),
        (0xdd, 8, (0, 0x8000000000000000, 0x3ff0000000000000, 0xbff8000000000000,
                   0x0010000000000000, 0x7fefffffffffffff, 0xfff0000000000000)),
    )
    index = 0
    for op, width, values in groups:
        for n, value in enumerate(values):
            q = run(op, value, width)
            assert q.returncode == 3 and b"guest halted" in q.stderr and len(q.stdout) == 108, q
            assert q.stdout[28:38] == oracle[index:index+10], (n, q.stdout.hex(), oracle[index:index+10].hex())
            assert (int.from_bytes(q.stdout[4:6], "little") >> 11) & 7 == 7
            assert int.from_bytes(q.stdout[8:10], "little") >> 14 == (1 if n < 2 else 2 if n == 6 else 0)
            index += 10
    for op, width, value in ((0xd9,4,1), (0xd9,4,0x7fc00000), (0xdd,8,1), (0xdd,8,0x7ff8000000000000)):
        q = run(op, value, width)
        assert q.returncode == 3 and not q.stdout and b"unsupported guest instruction" in q.stderr, q
    print("x87 loads: 14 native payload matches; 4 unmodeled inputs refused")
