#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actual CLI default/validation/failure lifecycle. No output success claim."""
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image


def main():
    plain, optional = sys.argv[1:]
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        kernel, initrd = root / "synthetic", root / "initrd"
        kernel.write_bytes(image()); initrd.write_bytes(b"I")
        args = [str(kernel), str(initrd), "32", "100", "reference"]
        def run(binary, *options):
            return subprocess.run([binary, *args, *options], capture_output=True, timeout=30)
        for binary in (plain, optional):
            baseline = run(binary)
            assert baseline.returncode == 3 and baseline.stdout == b"cI", baseline
            assert b"host-output-fixture" not in baseline.stderr, baseline
        absent = run(plain, "--gpu-virgl=gl", "--gpu-output=refuse")
        assert absent.returncode == 2 and not absent.stdout and b"Usage:" in absent.stderr
        for invalid in (("--gpu-output=refuse",),
                        ("--gpu-virgl=gl", "--gpu-output="),
                        ("--gpu-virgl=gl", "--gpu-output=refuse", "--gpu-output=refuse"),
                        ("--gpu-virgl=gl", "--gpu-output=refuse", "--gpu-device=1"),
                        ("--gpu-virgl=gl", "--gpu-output=" + "x" * 513)):
            result = run(optional, *invalid)
            assert result.returncode == 2 and not result.stdout and b"Usage:" in result.stderr, result
            assert b"host-output-fixture" not in result.stderr, result
        for option in ("refuse", "missing-display"):
            result = run(optional, "--gpu-virgl=gl", "--gpu-output=" + option)
            assert result.returncode == 2 and not result.stdout, result
            assert result.stderr.count(b"host-output-fixture opened") == 1, result
            assert result.stderr.count(b"host-output-fixture closed") == 1, result
            assert b"Cannot open explicitly selected native GPU output" in result.stderr, result
            assert b'"host_gpu"' not in result.stderr, result
        assert kernel.read_bytes() == image() and initrd.read_bytes() == b"I"
    print("Replay host output: default unchanged, explicit selection, pre-open validation and failed-owner cleanup PASS")


if __name__ == "__main__":
    main()
