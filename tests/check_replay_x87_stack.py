#!/usr/bin/env python3
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image

with tempfile.TemporaryDirectory() as tmp:
    kernel = pathlib.Path(tmp) / "kernel"
    command = sys.argv[1:] + [str(kernel), "-", "32", "1000", "reference"]

    def run(code):
        program = image()
        program[3072:3072 + len(code)] = code
        kernel.write_bytes(program)
        return subprocess.run(command, capture_output=True, timeout=30)

    # FCHS changes -1 back to +1 via FABS; FLDZ/FCHS produces -0.
    # Save all x87 state and emit its bytes through COM1.
    code = bytes.fromhex(
        "db e3 d9 e8 d9 e0 d9 e1 d9 ee d9 e0 "
        "bf 00 00 20 00 dd 37 89 fe ba f8 03 00 00 b9 6c 00 00 00 "
        "8a 06 ee ff c6 ff c9 75 f7 f4")
    q = run(code)
    assert q.returncode == 3 and b"guest halted" in q.stderr and len(q.stdout) == 108, q
    frame = q.stdout
    assert frame[:12] == bytes.fromhex("7f03ffff 0030ffff ff1fffff"), frame.hex()
    assert frame[28:38] == bytes.fromhex("00 00 00 00 00 00 00 00 00 80"), frame.hex()
    assert frame[38:48] == bytes.fromhex("00 00 00 00 00 00 00 80 ff 3f"), frame.hex()
    for code, retired in (("db e3 d9 e0 f4", 1), ("db e3 " + "d9 e8 "*9 + "f4", 9)):
        q = run(bytes.fromhex(code))
        assert q.returncode == 3
        assert not q.stdout and b"unsupported guest instruction" in q.stderr, q
        assert f"retired={retired} ".encode() in q.stderr, q
    print("x87 stack: FLD1/FLDZ, FCHS/FABS, 80-bit payload, TOP/tag, overflow/underflow refusal PASS")
