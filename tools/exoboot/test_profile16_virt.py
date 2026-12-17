#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real Profile16 EL3 runtime on QEMU virt with an ABI2 mailbox."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import signal
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
BASE = 0xb0200000
STOP = 0x504f5453


def linked_ttbr0(path, runtime, work):
    """Resolve the linked BSS address independently of guest readback."""
    elf = path.with_suffix(".elf")
    raw = work / "from-elf.bin"
    subprocess.run([os.environ.get("OBJCOPY", "aarch64-linux-gnu-objcopy"),
                    "-O", "binary", elf, raw], check=True)
    if raw.read_bytes() != runtime:
        raise ValueError("ELF and runtime image differ")
    symbols = subprocess.check_output([os.environ.get("NM", "aarch64-linux-gnu-nm"),
                                       "--defined-only", elf], text=True)
    offsets = [int(fields[0], 16) for fields in map(str.split, symbols.splitlines())
               if len(fields) == 3 and fields[1:] == ["b", "cache_mmu_tables"]]
    if (len(offsets) != 1 or offsets[0] % 4096
            or not 0x4000 <= offsets[0] <= 0x100000 - 6 * 4096):
        raise ValueError("expected six aligned table pages in the runtime BSS")
    return BASE + offsets[0]


def qmp(proc, command, **arguments):
    req = json.dumps(dict(execute=command, arguments=arguments))
    proc.stdin.write(req + "\n")
    proc.stdin.flush()
    while True:
        msg = json.loads(proc.stdout.readline())
        if "event" in msg:
            continue
        if "return" not in msg:
            raise RuntimeError(msg)
        return msg["return"]


def observe(proc, work, out, timeout):
    def snapshot():
        qmp(proc, "pmemsave", val=BASE + 4096, size=4096, filename="observed")
        return (work / "observed").read_bytes()

    greeting = json.loads(proc.stdout.readline())["QMP"]
    (out / "qemu.json").write_text(json.dumps(greeting, indent=2) + "\n")
    qmp(proc, "qmp_capabilities")
    if snapshot() != (work / "mailbox").read_bytes():
        raise RuntimeError("initial ABI2 mailbox differs from the loader input")
    qmp(proc, "cont")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        time.sleep(0.1)
        if struct.unpack_from("<I", snapshot(), 368 * 4)[0] == STOP:
            break
    qmp(proc, "stop")
    raw = snapshot()
    (out / "mailbox.bin").write_bytes(raw)
    regs = qmp(proc, "human-monitor-command", **{"command-line": "info registers"})
    (out / "registers.txt").write_text(regs)
    qmp(proc, "quit")
    return raw


def run_virt(work, out, timeout):
    cmd = [os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64"),
           "-machine", "virt,secure=on", "-cpu", "cortex-a57", "-smp", "1",
           "-m", "3072M", "-nodefaults", "-display", "none", "-nic", "none",
           "-serial", "none", "-S", "-qmp", "stdio", "-no-reboot"]
    # Generic loaders reject overlapping ROM regions. Leave the reserved
    # mailbox page out of the two immutable slices of the linked raw image.
    for name, address in (("entry", BASE), ("mailbox", BASE + 4096),
                          ("tail", BASE + 8192), ("kernel", 0xb4000000),
                          ("initrd", 0xb6000000)):
        cmd += ["-device", f"loader,file={name},addr={address:#x},force-raw=on"]
    cmd += ["-device", f"loader,addr={BASE:#x},cpu-num=0"]
    (out / "command.json").write_text(json.dumps(cmd, indent=2) + "\n")
    with (out / "qemu.log").open("w") as log, subprocess.Popen(
            cmd, cwd=work, text=True, stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=log) as proc:
        def stalled(*_):
            raise TimeoutError("QEMU monitor did not respond")
        previous = signal.signal(signal.SIGALRM, stalled)
        signal.alarm(timeout + 15)
        try:
            raw = observe(proc, work, out, timeout)
            if proc.wait(timeout=3):
                raise RuntimeError("QEMU exited abnormally")
            return raw
        finally:
            signal.alarm(0)
            signal.signal(signal.SIGALRM, previous)
            if proc.poll() is None:
                proc.kill()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("runtime", type=Path)
    p.add_argument("out", type=Path, help="new evidence directory")
    p.add_argument("--kernel", type=Path)
    p.add_argument("--initrd", type=Path)
    p.add_argument("--expect-line", help="require an exact guest line in the COM1 tail")
    p.add_argument("--timeout", type=int, default=15, help="seconds")
    args = p.parse_args()
    if bool(args.kernel) != bool(args.initrd) or args.timeout < 1:
        p.error("pass both assets or neither and select a positive timeout")
    if args.expect_line is not None and (not args.kernel or not args.expect_line
                                         or "\n" in args.expect_line or "\r" in args.expect_line):
        p.error("a single expected line requires a kernel and initrd")
    if args.runtime.stat().st_size != 2 << 20:
        p.error("a raw 2 MiB runtime is required")
    runtime = args.runtime.read_bytes()
    if any(runtime[4096:8192]):
        p.error("expected an empty mailbox page in the raw image")
    if args.kernel:
        if args.kernel.stat().st_size > 32 << 20 or args.initrd.stat().st_size > 2 << 20:
            p.error("asset exceeds its test reservation")
        kernel, initrd = args.kernel.read_bytes(), args.initrd.read_bytes()
    else:
        # Existing guest reads boot_params via RSI and emits 'cI' on COM1.
        kernel = runpy.run_path(str(ROOT / "tests/linux_replay_cli.py"))["image"]()
        initrd = b"I"
    out = args.out.resolve()
    out.mkdir(parents=True)
    hashes = {name: hashlib.sha256(data).hexdigest() for name, data in
              (("runtime", runtime), ("kernel", kernel), ("initrd", initrd))}
    (out / "inputs.json").write_text(json.dumps(hashes, indent=2) + "\n")
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        ttbr0 = linked_ttbr0(args.runtime, runtime, work)
        helper = work / "codec"
        subprocess.run([os.environ.get("HOST_CC", "cc"), "-Iinclude", "-std=c11",
                        "-Wall", "-Wextra", "-Werror", "-Wpedantic",
                        "tests/ld16_virt_mailbox.c", "source/linux_direct16_abi.c",
                        "-o", helper], cwd=ROOT, check=True)
        (work / "entry").write_bytes(runtime[:4096])
        (work / "tail").write_bytes(runtime[8192:])
        (work / "kernel").write_bytes(kernel)
        (work / "initrd").write_bytes(initrd)
        lease = hashlib.sha256(b"QEMU-virt-LD16-v1\0" + json.dumps(hashes).encode())
        initial = subprocess.check_output([helper], cwd=work, input=lease.digest())
        (work / "mailbox").write_bytes(initial)
        (out / "input.bin").write_bytes(initial)
        raw = run_virt(work, out, args.timeout)
        checks = json.loads(subprocess.check_output(
            [helper, "verify", hex(ttbr0)], input=initial + raw))
    w = struct.unpack("<1024I", raw)

    def pair(n):
        return w[n] | w[n + 1] << 32

    ring, total = raw[0x600:], w[356]
    at = total % len(ring)
    serial = ring[:total] if total <= len(ring) else ring[at:] + ring[:at]
    (out / "serial-tail.bin").write_bytes(serial)
    # A wrapped tail can start and end in the middle of a line.
    lines = serial.split(b"\n")[int(total > len(ring)):-1]
    matched = (sum(line.removesuffix(b"\r") == args.expect_line.encode()
                   for line in lines) if args.expect_line is not None else None)
    status = dict(platform="qemu-virt", synthetic=not args.kernel, state=w[336],
                  expected_ttbr0=hex(ttbr0), current_el=w[337], exception=w[338], esr=hex(pair(339)),
                  elr=hex(pair(341)), far=hex(pair(343)), mmu=w[345], layout=w[346],
                  run_status=w[347], retired=pair(348), calls=pair(350),
                  rip=hex(pair(352)), opcode=w[354], port=w[355], serial_bytes=total,
                  stack_used=w[358], guard_ok=w[359], memory=hex(pair(360)),
                  accounting=w[362], midr=hex(pair(363)), cpuectlr=hex(pair(365)),
                  smpen=bool(pair(365) & 64), serial_overflow=w[367],
                  expected_line=args.expect_line, matched_lines=matched,
                  stop=w[368] == STOP, inputs_unchanged=initial[640:1344] == raw[640:1344],
                  **checks)
    valid = (w[336] == 4 and w[337] == 12 and not any((w[338], w[345], w[346]))
             and status["stop"] and status["inputs_unchanged"] and all(checks.values())
             and status["smpen"] and not w[5] and w[49] == w[336]
             and w[359] == w[47] == 1 and 0 < w[358] == w[46] <= w[45]
             and not w[362] and not w[367] and pair(348) and pair(350))
    status["terminal_valid"] = bool(valid)
    (out / "status.json").write_text(json.dumps(status, indent=2) + "\n")
    print(json.dumps(status))
    serial_ok = matched in (None, 1) if args.kernel else serial == b"cI"
    return 0 if valid and serial_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
