#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check what an LD16 guest sees before spending time on a cold comparison."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image


TSC_PER_PIT = 8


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


def pit_elapsed(reload_at, retired):
    # OUT installs the count immediately before instruction k retires. The
    # divider phase comes from reset, including across slice boundaries.
    return retired // TSC_PER_PIT - (reload_at - 1) // TSC_PER_PIT


def check_irq0(mode, command, *, strobe):
    start = 0x1000200
    label = "mode 4 strobe" if strobe else "mode 2 periodic"
    control, count = (0x38, 9) if strobe else (0x34, 1193)
    # LIDT [RIP+0x59], remap both PICs, unmask IRQ0, program PIT0.
    setup = ((0x20, 0x11), (0xa0, 0x11), (0x21, 0x20), (0xa1, 0x28),
             (0x21, 4), (0xa1, 2), (0x21, 1), (0xa1, 1),
             (0x21, 0xfe), (0xa1, 0xff), (0x43, control),
             (0x40, count & 0xff), (0x40, count >> 8))
    code = bytearray.fromhex("0f 01 1d 59 00 00 00")
    for port, value in setup:
        code.extend((0xb0, value, 0xe6, port))
    # In mode 4, align the first HLT with a divider edge. Keep IF set at
    # the second HLT so an erroneously periodic strobe would wake it again.
    delay = 3 if strobe else 0
    code.extend(b"\x90" * delay + bytes.fromhex("fb f4"))  # STI / HLT
    if not strobe:
        code.append(0xfa)  # CLI after IRETQ from the periodic timer.
    code.extend(bytes.fromhex("ba f8 03 00 00 b0 5a ee f4"))  # COM1 Z / HLT
    code.extend(bytes(0x310 - len(code)))
    struct.pack_into("<HQ", code, 0x60, 0x20f, start + 0x100)
    handler = start + 0x80
    struct.pack_into("<HHBBHII", code, 0x100 + 16 * 0x20,
                     handler & 0xffff, 16, 0, 0x8e, handler >> 16, 0, 0)

    reload_at = 1 + 2 * len(setup)
    halted_at = reload_at + delay + 2
    # Mode 4 loads on the next clock, counts N to OUT low, then raises
    # IRQ0 on the rising edge one clock later.
    deadline = 1 + count + 1 if strobe else count
    idle = deadline - pit_elapsed(reload_at, halted_at)
    for loops in ((4,) if strobe else (4, 1024)):
        # MOV ECX,loops / DEC ECX / JNZ / MOV AL,EOI / OUT / IRETQ.
        body = b"\xb9" + struct.pack("<I", loops) + bytes.fromhex("ff c9 75 fc b0 20 e6 20 48 cf")
        code[0x80:0x80 + len(body)] = body
        run = probe(mode, command, code, 32768)
        retired = halted_at + (4 + 2 * loops) + (4 if strobe else 5)
        fields = {f"retired={retired}".encode(), b"calls=2", b"pit-wakes=1",
                  b"pending-wakes=0", b"rtc-wakes=0", f"idle-ticks={idle}".encode()}
        if run.stdout != b"Z" or not fields.issubset(run.stderr.split()):
            raise SystemExit(f"{mode}: {label} IRQ0 loops={loops}, expected {retired} retired "
                             f"and {idle} idle PIT ticks, COM1={run.stdout.hex()} {run.stderr!r}")
        print(f"{mode} {label} IRQ0 loops={loops} retired={retired} idle-ticks={idle} COM1=Z")


def check(mode, command):
    # Read all leaf-1 EDX bits through actual guest CPUID and serial OUT.
    code = bytes.fromhex("b8 01 00 00 00 0f a2 89 d0 ba f8 03 00 00 "
                         "ee c1 e8 08 ee c1 e8 08 ee c1 e8 08 ee f4")
    run = probe(mode, command, code, 100)
    if len(run.stdout) != 4:
        raise SystemExit(f"{mode}: incomplete CPUID.1:EDX serial readback, "
                         f"COM1={run.stdout.hex()} rc={run.returncode} {run.stderr!r}")
    edx = int.from_bytes(run.stdout, "little")
    # The qualified CX8 contract is present; partial FPU/MMX/FXSR/SSE/SSE2
    # implementations must not be presented as complete CPU features.
    if edx & 0x07800001 or not (edx & 0x100):
        raise SystemExit(f"{mode}: unqualified feature advertisement or missing CX8: "
                         f"CPUID.1:EDX={edx:08x}")
    print(f"{mode} CPUID.1:EDX={edx:08x}; partial FPU/MMX/FXSR/SSE/SSE2 clear")

    # Position PIT0 programming within, across and just beyond an 8192-step
    # slice. Read mode 0 immediately and after IN, OUT and ten NOPs with IF clear.
    for reload_at in (10, 8191, 8192, 8194):
        loops, extra = divmod(reload_at - 7, 2)
        code = (b"\xb9" + loops.to_bytes(4, "little") + bytes.fromhex("ff c9 75 fc")
                + b"\x90" * (extra + 1)
                + bytes.fromhex("ba f8 03 00 00 b0 10 e6 43 b0 04 e6 40 e4 40 ee")
                + b"\x90" * 10 + bytes.fromhex("e4 40 ee f4"))
        run = probe(mode, command, code, 8448)
        retired = reload_at + 15
        expected = bytes(4 - pit_elapsed(reload_at, t) for t in (reload_at, reload_at + 12))
        if (run.stdout != expected or f"retired={retired}".encode() not in run.stderr.split()
                or f"calls={1 + (retired - 1) // 8192}".encode() not in run.stderr.split()):
            raise SystemExit(f"{mode}: PIT reload at {reload_at}, expected {list(expected)}, "
                             f"COM1={run.stdout.hex()} {run.stderr!r}")
        print(f"{mode} PIT reload at {reload_at} reads {list(run.stdout)} retired={retired}")
    check_irq0(mode, command, strobe=False)
    check_irq0(mode, command, strobe=True)


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] not in ("reference", "native"):
        raise SystemExit("usage: linux_direct16_cpu_profile.py reference|native COMMAND [ARGS...]")
    check(sys.argv[1], sys.argv[2:])
