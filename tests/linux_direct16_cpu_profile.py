#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check what an LD16 guest sees before spending time on a cold comparison."""
from pathlib import Path
import subprocess
import sys
import tempfile

from linux_replay_cli import image


def probe(mode, command, code, budget):
    with tempfile.TemporaryDirectory() as folder:
        kernel = Path(folder) / "kernel"
        initrd = Path(folder) / "initrd"
        data = image()
        data[3072:3072 + len(code)] = code
        kernel.write_bytes(data)
        initrd.write_bytes(b"I")
        run = subprocess.run(command + [str(kernel), str(initrd), "1536", str(budget),
                                        mode, "--profile16"], capture_output=True, timeout=60)
    if run.returncode != 3 or b"stop=guest halted until an eligible interrupt" not in run.stderr:
        raise SystemExit(f"{mode}: unexpected probe stop, rc={run.returncode} {run.stderr!r}")
    return run


def check(mode, command):
    # MOV EAX,1 / CPUID / MOV EAX,EDX / MOV EDX,0x3f8 / OUT DX,AL / HLT
    code = bytes.fromhex("b8 01 00 00 00 0f a2 89 d0 ba f8 03 00 00 ee f4")
    run = probe(mode, command, code, 100)
    if len(run.stdout) != 1 or not (run.stdout[0] & 1):
        raise SystemExit(f"{mode}: diagnostic CPUID.1:EDX.FPU missing or failed probe, "
                         f"COM1={run.stdout.hex()} rc={run.returncode} {run.stderr!r}")
    print(f"{mode} diagnostic CPUID.1:EDX low byte {run.stdout.hex()}")

    # Position PIT0 programming within, across and just beyond an 8192-step
    # slice. OUT retires one tick after loading count 4. Read back immediately
    # and again after ten NOPs, with IF clear so IRQ delivery cannot interfere.
    for reload_at in (10, 8191, 8192, 8194):
        loops, extra = divmod(reload_at - 7, 2)
        code = (b"\xb9" + loops.to_bytes(4, "little") + bytes.fromhex("ff c9 75 fc")
                + b"\x90" * (extra + 1)
                + bytes.fromhex("ba f8 03 00 00 b0 10 e6 43 b0 04 e6 40 e4 40 ee")
                + b"\x90" * 10 + bytes.fromhex("e4 40 ee f4"))
        run = probe(mode, command, code, 8448)
        retired = reload_at + 15
        if (run.stdout != b"\x03\x00" or f"retired={retired}".encode() not in run.stderr.split()
                or f"calls={1 + (retired - 1) // 8192}".encode() not in run.stderr.split()):
            raise SystemExit(f"{mode}: PIT reload at {reload_at}, "
                             f"COM1={run.stdout.hex()} {run.stderr!r}")
        print(f"{mode} PIT reload at {reload_at} reads {list(run.stdout)} retired={retired}")


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("reference", "native"):
        raise SystemExit("usage: linux_direct16_cpu_profile.py reference|native COMMAND [ARGS...]")
    check(sys.argv[1], sys.argv[2:])
