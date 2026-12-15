#!/usr/bin/env python3
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image

with tempfile.TemporaryDirectory() as tmp:
    kernel=pathlib.Path(tmp)/"kernel"
    cmd=sys.argv[1:]+[str(kernel),"-","32","100","reference"]
    def guest(code):
        p=image()
        p[3072:3072+len(code)]=code
        kernel.write_bytes(p)
        return subprocess.run(cmd,capture_output=True,timeout=15)
    # Initialize checked RAM, set ZF, then ensure the next instruction
    # sees that flag and reads the stored byte after the fence.
    q=guest(bytes.fromhex("bf 00 00 20 00 c6 07 41 31 c0 0f ae e8 75 09 8a 07 ba f8 03 00 00 ee f4 f4"))
    assert q.returncode==3 and q.stdout==b"A" and b"guest halted" in q.stderr, q
    for op in ("0f ae ec","f3 0f ae e8","f0 0f ae e8"):
        q=guest(bytes.fromhex(op+" f4"))
        assert q.returncode==3 and not q.stdout and b"unsupported guest instruction" in q.stderr and b"retired=0 " in q.stderr,q
    print("LFENCE: preserves flags and RAM order; three unsupported encodings refused")
