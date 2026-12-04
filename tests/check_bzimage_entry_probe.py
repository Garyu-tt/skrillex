#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual probe CLI with a tiny direct-entry kernel fixture."""

from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile


def fixture():
    image = bytearray(0xA00 + 0x400)
    for offset, fmt, value in (
        (0x1F1, "B", 4), (0x1F4, "I", 0x40), (0x1FE, "H", 0xAA55),
        (0x200, "BB", (0xEB, 0x6A)), (0x202, "4s", b"HdrS"),
        (0x206, "H", 0x020F), (0x211, "B", 1), (0x230, "I", 0x200000),
        (0x236, "H", 1), (0x258, "Q", 0x1000000), (0x260, "I", 0x400),
    ):
        struct.pack_into("<" + fmt, image, offset, *(value if isinstance(value, tuple) else (value,)))
    # MOV EAX,[RSI+0x202] ; HLT. Observe the real staged boot_params signature.
    code = bytes.fromhex("8b8602020000f4")
    image[0xC00:0xC00 + len(code)] = code
    return image


def run(exe, path, *extra):
    return subprocess.run([exe, str(path), *extra], text=True, capture_output=True, timeout=10)


def check(condition, label, result):
    if not condition:
        raise RuntimeError(
            f"{label}: exit={result.returncode}\n{result.stdout}\n{result.stderr}"
        )


def main():
    exe = sys.argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        path = root / "kernel"
        valid = fixture()
        path.write_bytes(valid)
        result = run(exe, path)
        check(
            result.returncode == 10
            and re.search(r"stop=guest halted .*rip=0x1000207 retired=2\b", result.stdout)
            and "gprs=0000000053726448," in result.stdout,
            "valid direct-entry fixture", result,
        )
        repeated = run(exe, path)
        check(repeated.returncode == 10 and repeated.stdout == result.stdout, "determinism", repeated)
        deep = run(exe, path, "--deep")
        check(
            deep.returncode == 10 and "budget=1000000 max-slices=4096" in deep.stdout
            and "retired=2" in deep.stdout,
            "bounded extended probe", deep,
        )
        for options in (("--deep", "--deep"), ("native", "native"), ("--unknown",)):
            refused = run(exe, path, *options)
            check(refused.returncode == 2 and not refused.stdout, "invalid option", refused)
        bad = [
            ("truncated", valid[:-1]),
            ("wrong architecture", bytearray(valid)),
            ("overlapping loader memory", bytearray(valid)),
            ("range exceeds backing", bytearray(valid)),
        ]
        struct.pack_into("<H", bad[1][1], 0x236, 0)
        struct.pack_into("<Q", bad[2][1], 0x258, 0)
        struct.pack_into("<I", bad[3][1], 0x260, 0x8000000)
        for label, blob in bad:
            (root / "bad").write_bytes(blob)
            result = run(exe, root / "bad")
            check(result.returncode == 2 and not result.stdout, label, result)
        link = root / "link"
        link.symlink_to(path)
        for label, target in (("symlink", link), ("directory", root), ("missing", root / "missing")):
            result = run(exe, target)
            check(result.returncode == 2 and not result.stdout, label, result)
    print("direct-entry probe CLI: both budgets, deterministic replay, and 10 rejection cases passed")


if __name__ == "__main__":
    main()
