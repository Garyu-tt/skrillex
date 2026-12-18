#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bounded real guest/CLI checks; injected time never supplies guest output."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from linux_replay_cli import image


def main():
    normal, fixture = sys.argv[1:3]
    execution = sys.argv[3] if len(sys.argv) == 4 else "reference"
    assert len(sys.argv) in (3, 4) and execution in ("reference", "native")
    with tempfile.TemporaryDirectory() as directory:
        kernel, initrd = Path(directory) / "synthetic", Path(directory) / "initrd"
        kernel.write_bytes(image()); initrd.write_bytes(b"I")
        tail = [str(kernel), str(initrd), "32", "100", execution]

        def run(binary, *options, mode=None):
            env = dict(os.environ)
            env.pop("REPLAY_HOST_CLOCK_MODE", None)
            if mode:
                env["REPLAY_HOST_CLOCK_MODE"] = mode
            return subprocess.run([binary] + tail + list(options), env=env,
                                  capture_output=True, timeout=10)

        default = run(fixture)
        assert default.returncode == 3 and default.stdout == b"cI", default.stderr
        assert b"host-clock-fixture reads=0 waits=0 requested=0" in default.stderr
        assert b"clock-host-monotonic" not in default.stderr
        for binary in (normal, fixture):
            enabled = run(binary, "--clock-host-monotonic")
            assert enabled.returncode == 3 and enabled.stdout == default.stdout, enabled.stderr
            assert b"clock-host-monotonic tsc-hz=1193182 device-hz=1193182" in enabled.stderr
            assert b"clock-host-monotonic error=none waits=0 requested-wait-ns=0" in enabled.stderr
            assert b"stop=guest halted until an eligible interrupt" in enabled.stderr
            for options in (("--clock-host-monotonic", "--clock-host-monotonic"),
                            ("--clock-host-monotonic=1",)):
                denied = run(binary, *options)
                assert denied.returncode == 2 and not denied.stdout, denied.stderr
        for mode, detail in (("read-fail", b"Cannot sample"),
                             ("negative", b"Invalid host monotonic timestamp"),
                             ("bad-nsec", b"Invalid host monotonic timestamp"),
                             ("overflow", b"overflows uint64 nanoseconds"),
                             ("backward", b"error=backward time")):
            failed = run(fixture, "--clock-host-monotonic", mode=mode)
            assert failed.returncode == 3 and not failed.stdout, failed.stderr
            assert b"stop=host clock failure" in failed.stderr and detail in failed.stderr
            if mode != "backward":
                assert b"retired=0" in failed.stderr

        # Interruptible HLT with no eligible IRQ must sleep/poll, then stop at
        # the call cap. It never retires fake instructions while waiting.
        data = image(); data[3072:3074] = bytes.fromhex("fb f4")
        kernel.write_bytes(data)
        for binary, mode in ((normal, None), (fixture, None), (fixture, "interrupted")):
            halted = run(binary, "--clock-host-monotonic", "--max-calls=2", mode=mode)
            assert halted.returncode == 3 and not halted.stdout, halted.stderr
            assert b"error=none waits=1 requested-wait-ns=10000000" in halted.stderr
            assert b"retired=2" in halted.stderr and b"calls=2" in halted.stderr
            assert b"runner-call limit reached" in halted.stderr
        failed_wait = run(fixture, "--clock-host-monotonic", "--max-calls=2", mode="wait-fail")
        assert failed_wait.returncode == 3 and not failed_wait.stdout
        assert b"stop=host clock failure" in failed_wait.stderr and b"error=wait" in failed_wait.stderr
        assert b"retired=2" in failed_wait.stderr and b"calls=1" in failed_wait.stderr
    print("Host monotonic CLI: opt-in/default, real guest I/O, bounded HLT, EINTR, timestamp/wait failures: PASS")
    print("Host monotonic CLI runner mode=" + execution + ": PASS")


if __name__ == "__main__":
    main()
