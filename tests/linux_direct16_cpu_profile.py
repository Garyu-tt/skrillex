#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check what an LD16 guest sees before spending time on a cold comparison."""
from pathlib import Path
import subprocess
import sys
import tempfile

from linux_replay_cli import image


def check(mode, command):
    # MOV EAX,1 / CPUID / MOV EAX,EDX / MOV EDX,0x3f8 / OUT DX,AL / HLT
    code = bytes.fromhex("b8 01 00 00 00 0f a2 89 d0 ba f8 03 00 00 ee f4")
    with tempfile.TemporaryDirectory() as folder:
        kernel = Path(folder) / "kernel"
        initrd = Path(folder) / "initrd"
        data = image()
        data[3072:3072 + len(code)] = code
        kernel.write_bytes(data)
        initrd.write_bytes(b"I")
        run = subprocess.run(command + [str(kernel), str(initrd), "1536", "100",
                                        mode, "--profile16"], capture_output=True, timeout=60)
    if (run.returncode != 3 or b"stop=guest halted until an eligible interrupt" not in run.stderr
            or len(run.stdout) != 1 or not (run.stdout[0] & 1)):
        raise SystemExit(f"{mode}: diagnostic CPUID.1:EDX.FPU missing or failed probe, "
                         f"COM1={run.stdout.hex()} rc={run.returncode} {run.stderr!r}")
    print(f"{mode} diagnostic CPUID.1:EDX low byte {run.stdout.hex()}")


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("reference", "native"):
        raise SystemExit("usage: linux_direct16_cpu_profile.py reference|native COMMAND [ARGS...]")
    check(sys.argv[1], sys.argv[2:])
