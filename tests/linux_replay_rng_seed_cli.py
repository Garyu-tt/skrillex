#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Small real CLI/translated guest control; no OS boot or network activity."""
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
from linux_replay_cli import image


def seed_image(*, supported=True, stopped=False, faulted=False):
    data = image()
    # Kernel capability is part of the original synthetic protected image.
    struct.pack_into("<I", data, 0x268, 0x100)
    struct.pack_into("<4sIII", data, 2816, b"LToP", 16, 16,
                     0x80000009 if supported else 0x80000008)
    # Inspect the list through RSI; output header metadata only. Load fixture
    # seed bytes into RCX/RAX and point RSI at them to exercise log redaction.
    code = bytes.fromhex(
        "48 8b be 50 02 00 00 "  # rdi = boot_params.setup_data
        "48 85 ff 75 09 "        # if nonzero, use the record
        "ba f8 03 00 00 b0 4e ee f4 "  # absent: N, HLT
        "ba f8 03 00 00 b0 53 ee "      # present: S
        "8b 47 08 ee 8b 47 0c ee "      # type and size
        "48 8b 4f 10 48 8b 47 18 "      # private register contents
        "48 8d 77 10")                  # private operand contents
    # A canonical unmapped address exercises real post-stop delivery diagnostics.
    # The store's data remains the private fixture in RCX, never printed.
    code += bytes.fromhex("48 bb 00 00 00 00 00 40 00 00 48 89 0b" if faulted else
                          "49 0f 0b" if stopped else "f4")
    data[3072:3072 + len(code)] = code
    return data


normal, fixture, measure = sys.argv[1:]
with tempfile.TemporaryDirectory() as temp:
    kernel, initrd = pathlib.Path(temp) / "kernel", pathlib.Path(temp) / "initrd"
    initrd.write_bytes(b"I")

    def run(app, *options, profile=False, mode="partial"):
        return subprocess.run(
            [app, str(kernel), str(initrd), "1536" if profile else "32", "100", "reference"]
            + (["--profile16"] if profile else []) + list(options),
            env={**os.environ, "REPLAY_RNG_SEED_TEST": mode}, capture_output=True, timeout=30)

    kernel.write_bytes(seed_image())
    # Default does not call the provider, even when it would fail.
    old = run(fixture, mode="fail")
    assert old.returncode == 3 and old.stdout == b"N", (old.returncode, old.stderr)
    for profile in (False, True):
        for stopped in (False, True):
            kernel.write_bytes(seed_image(stopped=stopped))
            for fingerprint in (False, True):
                options = ("--code-fingerprint",) if fingerprint else ()
                seeded = run(fixture, "--rng-seed-host", *options, profile=profile)
                assert seeded.returncode == 3 and seeded.stdout == b"S\x09\x20", seeded.stderr
                assert b"source=getrandom guest-consumption=unverified" in seeded.stderr
                assert all(word not in seeded.stderr for word in (
                    b"guest-gpr", b"guest-xmm", b"guest-read", b"guest-bytes=", b" rcx="))
                # The hash covers executable bytes at RIP, never the seed in
                # RCX/RAX or the seed operand to which RSI now points.
                expected = hashlib.sha256(bytes.fromhex("49 0f 0b") + bytes(12)).hexdigest().encode()
                if fingerprint and stopped:
                    assert b"window=15 length=15 complete=1 sha256=" + expected in seeded.stderr
                else:
                    assert b"guest-code-fingerprint" not in seeded.stderr
                # Public test bytes still must not leak through hex/raw diagnostics.
                public = b"PUBLIC-TEST-SEED-NEVER-ENTROPY!!"
                for offset in range(0, 32, 8):
                    chunk = public[offset:offset + 8]
                    assert chunk not in seeded.stderr
                    assert chunk.hex().encode() not in seeded.stderr
                    assert chunk[::-1].hex().encode() not in seeded.stderr
        kernel.write_bytes(seed_image(faulted=True))
        for fingerprint in (False, True):
            options = ("--code-fingerprint",) if fingerprint else ()
            failed = run(fixture, "--rng-seed-host", *options, profile=profile)
            assert failed.returncode == 3 and failed.stdout == b"S\x09\x20", failed.stderr
            assert b"stop=guest interrupt or segment fault" in failed.stderr, failed.stderr
            assert all(word not in failed.stderr for word in (
                b"guest-gpr", b"guest-xmm", b"guest-read", b"guest-bytes=", b" rcx="))
            if fingerprint:
                assert b"fault-cpu " in failed.stderr and b" rbp=" in failed.stderr
                assert b" pf-active=0 pf-no-progress=0 pf-return-rsp=0000000000000000" in failed.stderr
                assert b"fault-controls cr2=0000400000000000" in failed.stderr
                assert b"fault-tables idtr-loaded=" in failed.stderr
                assert b"fault-raw-last-interrupt " in failed.stderr
                assert b"fault-final-slice exceptions=" in failed.stderr
                assert b"bytes=48890b000000000000000000000000\n" in failed.stderr
            else:
                assert b"fault-cpu " not in failed.stderr and b"fault-code " not in failed.stderr
                assert b"guest-code-fingerprint" not in failed.stderr
            public = b"PUBLIC-TEST-SEED-NEVER-ENTROPY!!"
            for offset in range(0, 32, 8):
                chunk = public[offset:offset + 8]
                assert chunk not in failed.stderr and chunk.hex().encode() not in failed.stderr
                assert chunk[::-1].hex().encode() not in failed.stderr
    kernel.write_bytes(seed_image())
    native = run(normal, "--rng-seed-host")
    assert native.returncode == 3 and native.stdout == b"S\x09\x20", native.stderr
    denied = run(fixture, "--rng-seed-host", mode="fail")
    assert denied.returncode == 2 and not denied.stdout
    assert b"Cannot supply host entropy" in denied.stderr and b"rng-seed-host setup-type=" not in denied.stderr
    for options in (("--rng-seed-host", "--rng-seed-host"), ("--rng-seed-host=1",),
                    ("--code-fingerprint", "--code-fingerprint"), ("--code-fingerprint=1",)):
        denied = run(fixture, *options)
        assert denied.returncode == 2 and not denied.stdout and b"Usage:" in denied.stderr
    for option in ("--rng-seed-host", "--code-fingerprint"):
        denied = run(measure, option, profile=True)
        assert denied.returncode == 2 and not denied.stdout and b"Usage:" in denied.stderr
    kernel.write_bytes(seed_image(supported=False))
    denied = run(fixture, "--rng-seed-host")
    assert denied.returncode == 2 and not denied.stdout and b"Cannot supply host entropy" in denied.stderr
print("Opt-in, translated record, native source, redaction, bounded final-fault context and CLI refusal: PASS")
