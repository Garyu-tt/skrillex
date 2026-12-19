#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Real small replay: default equivalence, coherent stats and clock failures."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from linux_replay_cli import image


def stats(stderr):
    return [dict(field.split(b"=", 1) for field in line.split()[1:])
            for line in stderr.splitlines() if line.startswith(b"runtime-stats ")]


def ordinary(stderr):
    return b"\n".join(line for line in stderr.splitlines()
                      if not line.startswith((b"runtime-stats ", b"stats-clock-fixture ")))


def main():
    # MODE NORMAL [--clock-fixture FIXTURE]; NORMAL can be a quoted command
    # prefix supplied as separate argv items (e.g. qemu-aarch64 -cpu cortex-a57).
    mode = sys.argv[1]
    assert mode in ("reference", "native")
    args = sys.argv[2:]
    if "--clock-fixture" in args:
        split = args.index("--clock-fixture")
        command, fixture = args[:split], args[split + 1:]
    else:
        command, fixture = args, []
    assert command
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        kernel, initrd = root / "synthetic", root / "initrd"
        data = image(long_rep=True)
        # The synthetic kernel explicitly advertises the existing seed loader
        # capability. Default execution never consumes this metadata.
        struct.pack_into("<I", data, 0x268, 0x100)
        struct.pack_into("<4sIII", data, 2816, b"LToP", 16, 16, 0x80000009)
        kernel.write_bytes(data); initrd.write_bytes(b"I")
        tail = [str(kernel), str(initrd), "32", "20000", mode]

        def run(prefix, *options, clock=None):
            env = dict(os.environ)
            env.pop("REPLAY_STATS_CLOCK_MODE", None)
            if clock is not None:
                env["REPLAY_STATS_CLOCK_MODE"] = clock
            return subprocess.run(prefix + tail + list(options), env=env,
                                  capture_output=True, timeout=30)

        default = run(command, "--progress=1")
        enabled = run(command, "--progress=1", "--runtime-stats")
        assert default.returncode == enabled.returncode == 3
        assert default.stdout == enabled.stdout == b"Z" * 3073 + b"cI"
        assert not stats(default.stderr) and ordinary(default.stderr) == ordinary(enabled.stderr)
        progress = [line for line in enabled.stderr.splitlines() if line.startswith(b"progress ")]
        observed = stats(enabled.stderr)
        assert len(observed) == len(progress) + 1 == 4, enabled.stderr
        for row, line in zip(observed, progress):
            expected = dict(field.split(b"=", 1) for field in line.split()[1:])
            assert all(row[key] == expected[key] for key in (b"retired", b"calls", b"rip"))
            assert row[b"final"] == b"0"
        last = observed[-1]
        assert last[b"final"] == b"1" and last[b"retired"] == b"15380" and last[b"calls"] == b"5"
        assert all(row[b"mode"] == mode.encode() and row[b"clock-valid"] == b"1" and
                   row[b"counter-overflow"] == row[b"accounting-fault"] == b"0" and
                   row[b"results"] == row[b"calls"] for row in observed)
        for key in (b"elapsed-ns", b"native-blocks", b"cache-hits", b"results"):
            values = [int(row[key]) for row in observed]
            assert values == sorted(values), (key, values)
        if mode == "native":
            assert int(last[b"native-blocks"]) > 0 and int(last[b"cache-hits"]) > 0
        else:
            assert all(row[b"native-blocks"] == b"0" for row in observed)
        final_only = run(command, "--runtime-stats")
        assert final_only.returncode == 3 and final_only.stdout == default.stdout
        assert len(stats(final_only.stderr)) == 1 and stats(final_only.stderr)[0][b"final"] == b"1"
        seeded = run(command, "--runtime-stats", "--rng-seed-host")
        assert seeded.returncode == 3 and seeded.stdout == default.stdout, seeded.stderr
        assert len(stats(seeded.stderr)) == 1 and b"sensitive-diagnostics=omitted" in seeded.stderr
        assert not any(label in seeded.stderr for label in
                       (b"guest-xmm", b"guest-read", b"guest-bytes", b" rax=", b" rcx="))
        for options in (("--runtime-stats", "--runtime-stats"), ("--runtime-stats=1",)):
            denied = run(command, *options)
            assert denied.returncode == 2 and not denied.stdout and not stats(denied.stderr)
        if fixture:
            plain = run(fixture, "--progress=1")
            assert plain.returncode == 3 and plain.stdout == default.stdout
            assert b"stats-clock-fixture calls=0" in plain.stderr and not stats(plain.stderr)
            assert ordinary(plain.stderr) == ordinary(default.stderr)
            for clock, calls, valid in (("ok", 5, b"1"), ("start-fail", 1, b"0"),
                                        ("report-fail", 2, b"0"), ("backward", 2, b"0")):
                actual = run(fixture, "--progress=1", "--runtime-stats", clock=clock)
                assert actual.returncode == 3 and actual.stdout == default.stdout
                assert ordinary(actual.stderr) == ordinary(default.stderr)
                assert f"stats-clock-fixture calls={calls}".encode() in actual.stderr
                rows = stats(actual.stderr)
                assert len(rows) == 4 and all(row[b"clock-valid"] == valid for row in rows)
                if valid == b"0":
                    assert all(row[b"elapsed-ns"] == b"0" for row in rows)
                else:
                    assert [int(row[b"elapsed-ns"]) for row in rows] == [100000000, 200000000, 300000000, 400000000]
    print(f"Replay statistics CLI ({mode}): real yielded guest, unchanged default/progress, coherent final counters, seed redaction, bounded clock calls/failure PASS")


if __name__ == "__main__":
    main()
