#!/usr/bin/env python3
"""Verify the trusted local replay snapshot ABI with a synthetic guest."""
import pathlib
import re
import subprocess
import sys
import tempfile
from linux_replay_cli import image

with tempfile.TemporaryDirectory() as work:
    w = pathlib.Path(work)
    kernel, rd, snap = (w / x for x in ("kernel", "initrd", "checkpoint"))
    kernel.write_bytes(image(long_rep=True))
    rd.write_bytes(b"I")
    command = sys.argv[1:] + [str(kernel), str(rd), "32", "20000", "reference"]
    def run(*args):
        return subprocess.run(command + list(args), capture_output=True, timeout=30)
    cold = run()
    saved = run(f"--save-local={snap}", "--after=8192")
    resumed = run(f"--resume-local={snap}")
    assert cold.returncode == saved.returncode == resumed.returncode == 3, (cold, saved, resumed)
    assert cold.stdout == saved.stdout == b"Z" * 3073 + b"cI"
    assert resumed.stdout and len(resumed.stdout) < len(cold.stdout)
    assert cold.stdout.endswith(resumed.stdout)
    saved_at = re.search(rb"saved-local retired=(\d+) calls=(\d+)", saved.stderr)
    resumed_at = re.search(rb"resumed-local retired=(\d+) calls=(\d+)", resumed.stderr)
    assert saved_at and resumed_at and saved_at.groups() == resumed_at.groups()
    assert int(saved_at[1]) >= 8192
    def terminal(run):
        return [line for line in run.stderr.splitlines() if line.startswith(b"stop=")]
    assert terminal(cold) == terminal(saved) == terminal(resumed), (cold.stderr, resumed.stderr)
    assert b"guest halted" in terminal(resumed)[0]
    # Untrusted or unexpected input is not used as a live saved state.
    rd.write_bytes(b"X")
    assert run(f"--resume-local={snap}").returncode == 2
    rd.write_bytes(b"I")
    with snap.open("r+b") as f:
        f.seek(-1, 2)
        value = f.read(1)
        f.seek(-1, 2)
        f.write(bytes([value[0] ^ 1]))
    assert run(f"--resume-local={snap}").returncode == 2
    with snap.open("r+b") as f:
        f.truncate(snap.stat().st_size - 1)
    assert run(f"--resume-local={snap}").returncode == 2
    assert run(f"--save-local={snap}", "--after=8192").returncode == 2
    assert run(f"--save-local={w / 'second'}").returncode == 2
    assert run("--after=8192").returncode == 2
    print("Checkpoint parity: identical terminal state; 6 invalid cases refused; "
          f"resume emitted {len(resumed.stdout)} of {len(cold.stdout)} serial bytes")
