#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure original BusyBox file checks on Linux AMD64 with the user PMU."""

import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import platform
from statistics import median
import struct
import tempfile

from cache_probe import require
from static_elf_probe import MUSL, XORG

BUSYBOX = "3ea1250fe9c1b8f11a9e5ca133d0c1b7820d0247566787d6c91ec02a8c19c21b"
ELFS = {
    **XORG,
    "xauth": "ffcb5f569bf9fce94cbf37f5d61790d463508c6122511a5f4c6e280d3633086e",
    "xdpyinfo": "0d6934a0a06afe4dce863fc5f5990c4455ba8cfcb7f84359ce1c34777884a3b1",
    "xmessage": "ca83b8076654a9022a76a598bdbb23d30f6a02963b62cddf051aefe5d4a11bc4",
}


def pmu_count(argv, expected_stdout):
    """Measure just this child, from exec through exit. No CPU-wide event."""
    # PERF_TYPE_HARDWARE, VER0, PERF_COUNT_HW_INSTRUCTIONS, read enabled/running
    # times, disabled until exec, exclude kernel and hypervisor.
    attr = struct.pack("=IIQQQQQ16x", 0, 64, 1, 0, 0, 3, 1 | 32 | 64 | 4096)
    libc = ctypes.CDLL(None, use_errno=True)
    gate, trigger = os.pipe()
    reader, writer = os.pipe()
    child = os.fork()
    if child == 0:
        try:
            os.close(trigger)
            os.close(reader)
            os.dup2(writer, 1)
            if os.read(gate, 1) != b"1":
                os._exit(125)
            os.execve(argv[0], argv, {"LC_ALL": "C", "PATH": "/usr/bin:/bin"})
        finally:
            os._exit(126)
    os.close(gate)
    os.close(writer)
    event = libc.syscall(298, attr, child, -1, -1, 0)  # x86_64 perf_event_open
    err = ctypes.get_errno()
    if event >= 0:
        os.write(trigger, b"1")
    os.close(trigger)
    with os.fdopen(reader, "rb") as stream:
        output = stream.read()
    status = os.waitpid(child, 0)[1]
    if event < 0:
        raise OSError(err, os.strerror(err))
    with os.fdopen(event, "rb", buffering=0) as pmu:
        insns, enabled, running = struct.unpack("=QQQ", pmu.read(24))
    require(status == 0 and output == expected_stdout, "BusyBox failed or digest mismatch")
    require(insns > 0 and enabled == running > 0, "inactive or multiplexed PMU")
    return insns


def measure(offline, originals):
    require(platform.system() == "Linux" and platform.machine() == "x86_64", "Linux AMD64 only")
    loader = offline / "ld-musl-x86_64.so.1"
    busybox = offline / "busybox"
    for path, digest in ((loader, MUSL), (busybox, BUSYBOX)):
        require(hashlib.sha256(path.read_bytes()).hexdigest() == digest, "wrong executable")
    argv = [str(loader), str(busybox), "sha256sum"]

    def run(path, digest=None):
        body = path.read_bytes()
        expected = hashlib.sha256(body).hexdigest()
        require(digest is None or expected == digest, "wrong ELF")
        output = f"{expected}  {path}\n".encode()
        counts = [pmu_count(argv + [str(path)], output) for _ in range(3)]
        return dict(bytes=len(body), sha256=expected, samples=counts, median=median(counts))

    samples = {}
    with tempfile.TemporaryDirectory(dir=".") as scratch:
        path = Path(scratch) / "zeros"
        for n in (0, 1, 2):
            path.write_bytes(bytes(n * 1048576))
            samples[str(n)] = run(path)
    elfs = {name: run(originals / name, digest) for name, digest in ELFS.items()}
    return {
        "scope": "Native AMD64 BusyBox user-mode instructions only. No Switch or guest kernel.",
        "kernel": platform.release(),
        "busybox_sha256": BUSYBOX, "musl_sha256": MUSL,
        "zeros_mib": samples,
        "instructions_per_mib": [
            samples[str(n)]["median"] - samples[str(n - 1)]["median"] for n in (1, 2)],
        "files": elfs,
        "bytes_per_pass": sum(d["bytes"] for d in elfs.values()),
        "sum_of_median_counts": sum(d["median"] for d in elfs.values()),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("offline", type=Path, help="directory with original BusyBox and musl")
    parser.add_argument("originals", type=Path, help="original-xorg-attribution-01 directory")
    options = parser.parse_args()
    print(json.dumps(measure(options.offline, options.originals), indent=2))
