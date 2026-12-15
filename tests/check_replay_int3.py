#!/usr/bin/env python3
"""INT3 is a trap: push the following RIP, without synthesizing an error code."""
import pathlib
import struct
import subprocess
import sys
import tempfile
from linux_replay_cli import image

def payload(gate, enable_if):
    base = 0x1000200
    p = bytearray(1024)
    code = bytes.fromhex("0f 01 1d 59 00 00 00") + (b"\xfb" if enable_if else b"\xfa")
    code += bytes.fromhex("90 cc ba f8 03 00 00 b0 52 ee f4")
    p[:len(code)] = code
    # Report saved RIP low byte, live IF, and finally return using the frame.
    handler = bytes.fromhex("ba f8 03 00 00 8a 04 24 ee 9c 58 c1 e8 08 24 02 ee 48 cf")
    p[0x80:0x80+len(handler)] = handler
    struct.pack_into("<HQ", p, 0x60, 0x3f, base+0x180)
    if gate:
        struct.pack_into("<HHBBHII", p, 0x1b0, (base+0x80)&0xffff, 16, 0, gate, 0x100, 0, 0)
    return p

with tempfile.TemporaryDirectory() as tmp:
    kernel = pathlib.Path(tmp) / "kernel"
    cmd = sys.argv[1:] + [str(kernel), "-", "32", "100", "reference"]
    for gate, enable_if in [(0x8f, False), (0x8e, False), (0x8f, True), (0x8e, True),(0,False)]:
        program = image()
        program[3072:] = payload(gate, enable_if)
        kernel.write_bytes(program)
        q = subprocess.run(cmd, capture_output=True, timeout=15)
        assert q.returncode == 3, q
        if gate:
            assert q.stdout == bytes([10,2 if enable_if and gate==0x8f else 0])+b"R", q
            assert b"guest halted" in q.stderr, q
        else:
            assert not q.stdout and b"interrupt" in q.stderr and b"retired=3 " in q.stderr, q
    print("INT3: next RIP, interrupt/trap IF behavior, missing gate PASS")
