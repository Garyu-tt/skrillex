#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys
import tempfile
from linux_replay_cli import image

def payload(pending, gate=True, recursive=False):
    load = 0x1000200
    p = bytearray(1024)
    p[:19] = bytes.fromhex("0f 01 1d 59 00 00 00 dd 25 f3 02 00 00 d9 2d 59 03 00 00")
    p[19:19+9] = bytes.fromhex("9b ba f8 03 00 00 b0 52 ee")
    p[28] = 0xf4
    # Read the return RIP low byte; clear the pending exception and IRETQ
    # to the same FWAIT, which can then retire.
    handler = bytes.fromhex("ba f8 03 00 00 8a 04 24 ee db e2 df e0 c1 e8 08 ee 48 cf")
    if recursive:
        handler = b"\x9b"
    p[0x80:0x80+len(handler)] = handler
    struct.pack_into("<HQ", p, 0x60, 0x10f, load+0x180)
    if gate:
        struct.pack_into("<HHBBHII", p, 0x280, (load + 0x80) & 0xffff, 16, 0, 0x8e, 0x100, 0, 0)
    p[0x300:0x30c] = bytes.fromhex("7f03ffff 0000ffff ffffffff")
    if pending:
        p[0x304] = 0x20
    struct.pack_into("<H", p, 0x36c, 0x35f)
    return p

with tempfile.TemporaryDirectory() as tmp:
    kernel = pathlib.Path(tmp) / "kernel"
    cmd = sys.argv[1:] + [str(kernel), "-", "32", "100", "reference"]
    for pending, gate, recursive in [(False, True, False), (True, True, False),
                                     (True, False, False), (True, True, True)]:
        program = image()
        program[3072:] = payload(pending, gate, recursive)
        kernel.write_bytes(program)
        q = subprocess.run(cmd, capture_output=True, timeout=15)
        assert q.returncode == 3, q
        if gate and not recursive:
            assert q.stdout == (b"\x13\x00R" if pending else b"R"), q
            assert b"guest halted" in q.stderr, q
        else:
            assert not q.stdout and b"interrupt" in q.stderr and b"retired=3 " in q.stderr, q
    print("FWAIT: clean, #MF/restart, missing gate, recursive gate PASS")
