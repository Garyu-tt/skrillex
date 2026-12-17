#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Alternate between two valid virtual aliases of a guest page."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image


def aliases(count, prefix):
    # PML4[511] points to the boot PDPT. Two indirect branches enter
    # opposite canonical halves without changing page ownership or CPL.
    start = 0x1000200
    data = image()
    high = (prefix | (start + 0x80))
    code = bytes.fromhex("bf 00 00 07 00 c7 87 f8 0f 00 00 03 10 07 00")
    code += b"\xb9" + struct.pack("<I", count)
    code += b"\x48\xb8" + struct.pack("<Q", high)
    code += b"\xbb" + struct.pack("<I", start + len(code) + 7)
    code += bytes.fromhex("ff e0 ff c9 75 fa ba f8 03 00 00 b0 57 ee f4")
    data[3072:3072 + len(code)] = code
    data[3072 + 0x80:3072 + 0x82] = b"\xff\xe3"
    return data


def run(mode, command, count, budget, prefix=0xffffff8000000000):
    with tempfile.TemporaryDirectory() as temp:
        kernel, initrd = Path(temp)/"kernel", Path(temp)/"initrd"
        kernel.write_bytes(aliases(count, prefix))
        initrd.write_bytes(b"I")
        result = subprocess.run(command + [str(kernel), str(initrd), "1536", str(budget),
                                          mode, "--profile16"], capture_output=True, timeout=60)
    print(mode, count, budget, hex(prefix), result.stdout, result.stderr.decode().strip(), flush=True)
    assert result.returncode == 3
    return result


if __name__ == "__main__":
    mode, command = sys.argv[1], sys.argv[2:]
    for count in (2, 96):
        test = run(mode, command, count, 500)
        assert test.stdout == b"W" and b"stop=guest halted" in test.stderr
        assert f"retired={9 + 4 * count} ".encode() in test.stderr
        assert b"calls=1 " in test.stderr
    # 134 retired is the old 65th-transition failure. An exact budget
    # still stops here, even with a usable high alias.
    short = run(mode, command, 96, 134)
    assert not short.stdout and b"stop=guest instruction budget exhausted" in short.stderr
    assert b"retired=134 " in short.stderr
    hole = run(mode, command, 1, 100, 0x0000800000000000)
    assert not hole.stdout and b"stop=execution failed" in hole.stderr
    assert b"retired=5 " in hole.stderr and b"memory=0000800001000280" in hole.stderr
    absent = run(mode, command, 1, 100, 0xfffffe8000000000)
    assert not absent.stdout and b"stop=guest interrupt or segment fault" in absent.stderr
    assert b"retired=6 " in absent.stderr and b"memory=fffffe8001000280" in absent.stderr
    print(mode, "paired canonical windows, bounded execution, hole and absent PML4: PASS")
