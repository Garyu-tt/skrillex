#!/usr/bin/env python3
"""The integer-only replay may expose x87 environment probes, but not FPU."""
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image

def exercise(base, work, code):
    kernel = work / "kernel"
    data = image()
    data[3072:3072 + len(code)] = code
    kernel.write_bytes(data)
    return subprocess.run(base + [str(kernel), "-", "32", "100", "reference"],
                          capture_output=True, timeout=30)

base = sys.argv[1:]
with tempfile.TemporaryDirectory() as scratch:
    w = pathlib.Path(scratch)
    # CPUID.1: EDX bit 0, emit AL to COM1, then halt.
    q = exercise(base, w, bytes.fromhex("b8 01 00 00 00 31 c9 0f a2 89 d0 24 01 ba f8 03 00 00 ee f4"))
    assert q.returncode == 3 and q.stdout == b"\x00" and b"guest halted" in q.stderr, q
    # FNINIT + FNSTSW AX produces the reset status (zero).
    q = exercise(base, w, bytes.fromhex("db e3 df e0 ba f8 03 00 00 ee f4"))
    assert q.returncode == 3 and q.stdout == b"\x00" and b"guest halted" in q.stderr, q
    for op in ("d9 e8", "dd 36", "0f ae 06"):
        # FLD1, FNSAVE and FXSAVE remain unmodeled in this runtime.
        q = exercise(base, w, bytes.fromhex("db e3 " + op + " f4"))
        assert q.returncode == 3 and not q.stdout and b"unsupported guest instruction" in q.stderr, q
    print("FPU bit clear; FNINIT/FNSTSW environment works; arithmetic/save forms still unsupported")
