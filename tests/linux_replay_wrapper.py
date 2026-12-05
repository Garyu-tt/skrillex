#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the report through the real replay entry and explicit log fixtures."""
import pathlib
import subprocess
import sys
import tempfile
from linux_replay_cli import image

wrapper = pathlib.Path(__file__).resolve().parents[1] / "tools/linux/run_bounded_replay.sh"
replay = pathlib.Path(sys.argv[1]).resolve()


def run(root, name, command, budget, progress, bzimage, initrd, expected_code):
    d = root / name
    d.mkdir()
    result = subprocess.run(
        ["bash", str(wrapper), str(command), str(bzimage), str(initrd),
         "32", budget, "30s", progress], cwd=d, capture_output=True, timeout=40,
    )
    assert result.returncode == expected_code, (name, result.returncode, result.stdout, result.stderr)
    pairs = [line.split("=", 1) for line in (d / "result.txt").read_text().splitlines()]
    assert len({key for key, value in pairs}) == len(pairs), pairs
    return dict(pairs)


with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    bzimage, initrd = root / "synthetic", root / "initrd"
    bzimage.write_bytes(image())
    initrd.write_bytes(b"I")
    halted = run(root, "halt", replay, "100", "100", bzimage, initrd, 0)
    assert halted["termination"] == "guest_stop", halted
    assert halted["last_progress_retired"] == "not_recorded", halted
    assert halted["terminal_retired"] == "8" and halted["terminal_rip"] == "0000000001000218", halted
    assert halted["LINUX_INIT_MARKER"] == "not_observed", halted
    budget = run(root, "budget", replay, "0004", "4", bzimage, initrd, 0)
    assert budget["termination"] == "instruction_budget" and budget["terminal_retired"] == "4", budget
    fixture = root / "transcript-fixture"
    # Model a runner cap or an early engine stop without expensive guest loops.
    terminal = ("stop=guest instruction budget exhausted rip=0000000000012345 retired=8 "
                "opcode=0 memory=0000000000000000 port=0000 calls=262144 rcx=0000000000000000")
    for name, text, expected, rc in (
        ("call-limit", terminal + "\nrunner-call limit reached", "runner_call_limit", 0),
        ("early", terminal, "early_engine_stop", 0),
        ("truncated", "stop=guest instruction budget exhausted rip=0000000000012345",
         "missing_guest_stop", 1),
    ):
        fixture.write_text("#!/bin/sh\nprintf '%s\\n' '" + text + "' >&2\nexit 3\n")
        fixture.chmod(0o700)
        report = run(root, name, fixture, "100", "100", bzimage, initrd, rc)
        assert report["termination"] == expected, report
        assert report["terminal_retired"] == ("not_recorded" if rc else "8"), report

print("Linux replay wrapper: real HLT/budget and bounded transcript classifications PASS")
