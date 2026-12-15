#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image

def payload(controls, op, gate=True):
    base = 0x1000200
    p = bytearray(1024)
    code = bytes.fromhex("0f 01 1d 59 00 00 00 b8") + struct.pack("<I", 0x80010031 | controls)
    code += bytes.fromhex("0f 22 c0") + op + bytes.fromhex("ba f8 03 00 00 b0 52 ee f4")
    p[:len(code)] = code
    # Echo saved RIP low byte (15), clear TS/EM, and resume the faulting instruction.
    handler = bytes.fromhex("ba f8 03 00 00 8a 04 24 ee b8 31 00 01 80 0f 22 c0 48 cf")
    p[0x80:0x80+len(handler)] = handler
    struct.pack_into("<HQ", p, 0x60, 0x7f, base+0x180)
    if gate:
        struct.pack_into("<HHBBHII", p, 0x1f0, (base+0x80)&0xffff, 16, 0, 0x8e, 0x100, 0, 0)
    return p

with tempfile.TemporaryDirectory() as tmp:
    kernel = pathlib.Path(tmp) / "kernel"
    cmd = sys.argv[1:] + [str(kernel), "-", "32", "100", "reference"]
    def guest(controls, op, gate=True):
        p = image()
        p[3072:] = payload(controls, op, gate)
        kernel.write_bytes(p)
        return subprocess.run(cmd, capture_output=True, timeout=15)

    # Tests all MP/EM/TS settings, for both FWAIT and a normal x87 opcode.
    for controls in range(0, 16, 2):
        for op, fault in [(b"\x9b", controls&0xa==0xa), (b"\xd9\xe8", bool(controls&0xc))]:
            q = guest(controls, op)
            assert q.returncode == 3 and b"guest halted" in q.stderr, q
            assert q.stdout == (b"\x0fR" if fault else b"R"), (controls, op, q)
    q = guest(8, b"\xd9\xe8", gate=False)
    assert q.returncode == 3 and not q.stdout and b"interrupt" in q.stderr and b"retired=3 " in q.stderr, q
    print("x87 #NM: 16 CR0 settings/opcode pairs and missing-gate refusal PASS")
