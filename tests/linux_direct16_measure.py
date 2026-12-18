#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the separate hosted measurement target without booting an OS."""
from pathlib import Path
import subprocess
import sys
import tempfile

from linux_replay_cli import image

with tempfile.TemporaryDirectory() as temp:
    kernel, initrd = Path(temp)/'kernel', Path(temp)/'initrd'
    kernel.write_bytes(image())
    initrd.write_bytes(b'I')
    standard, measure = sys.argv[1:]

    def probe(app, budget, *opts, mode="reference", profile=True):
        cmd = [app, kernel, initrd, "1536" if profile else "32", str(budget), mode]
        if profile:
            cmd.append("--profile16")
        return subprocess.run(cmd + list(opts), capture_output=True, timeout=30)

    end = 440000 * 8192
    for run in (probe(standard, 3200000001),
                probe(measure, end+1),
                probe(measure, end, "--max-calls=440001"),
                probe(measure, end, mode="native"),
                probe(measure, end, profile=False),
                probe(measure, end, "--cmdline=unwanted"),
                probe(measure, end, "--serial-stdin"),
                probe(measure, end, "--extended-boot-budget"),
                probe(measure, end, "--disk-ro=dummy"),
                probe(measure, end, "--disk-rw=dummy"),
                probe(measure, end, "--media-ro=dummy")):
        assert run.returncode == 2 and not run.stdout and b"Usage:" in run.stderr, run
    test = probe(measure, end, "--max-calls=1")
    assert test.returncode == 3 and test.stdout == b"cI"
    assert b"host-measurement-only budget=3604480000 max-calls=1" in test.stderr
    assert b"stop=guest halted" in test.stderr and b"calls=1 " in test.stderr
    short = probe(measure, 1)
    assert not short.stdout and b"budget exhausted" in short.stderr and b"retired=1 " in short.stderr
print("Separate hosted measurement, original ceiling, devices, mode and exact bounds: PASS")
