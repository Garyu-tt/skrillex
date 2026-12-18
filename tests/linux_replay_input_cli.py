#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Real runner/translated MMIO and CLI, test-only libevdev native boundaries.
No Linux boot or actual physical human-input delivery claim.
"""
import json
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image


def run(binary, kernel, initrd, *options):
    return subprocess.run([binary, str(kernel), str(initrd), "32", "1000", "reference",
                           "--max-calls=10", *options], capture_output=True, timeout=30)


def code_image(kernel, code):
    data = image()
    data[3072:3072 + len(code)] = code
    kernel.write_bytes(data)


def main():
    plain, real, fixture = sys.argv[1:]
    first, second = "/skrillex-test-input/0", "/skrillex-test-input/1"
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        kernel, initrd = root / "synthetic", root / "initrd"
        kernel.write_bytes(image()); initrd.write_bytes(b"I")
        baseline = run(plain, kernel, initrd)
        optional = run(real, kernel, initrd)
        assert baseline.returncode == optional.returncode == 3
        assert baseline.stdout == optional.stdout == b"cI"
        assert b"input-evdev" not in optional.stderr and b"input_native" not in optional.stderr
        denied = run(plain, kernel, initrd, "--input-evdev", first)
        assert denied.returncode == 2 and not denied.stdout and b"Usage:" in denied.stderr

        for options in (("--input-evdev",), ("--input-evdev", ""),
                        ("--input-evdev", "--rtc-host"), ("--input-evdev=" + first,),
                        ("--input-evdev", first, "--input-evdev", first),
                        ("--input-evdev", first, "--input-evdev", second, "--input-evdev", "third")):
            invalid = run(fixture, kernel, initrd, *options)
            assert invalid.returncode == 2 and not invalid.stdout and b"Usage:" in invalid.stderr, invalid
            assert b"input_native_capabilities" not in invalid.stderr

        # A regular file is rejected by real libevdev, and is never modified.
        regular = root / "not-evdev"
        regular.write_bytes(b"unmodified native fixture")
        denied = run(real, kernel, initrd, "--input-evdev", str(regular))
        assert denied.returncode == 2 and not denied.stdout
        assert b"Cannot attach explicitly selected native evdev input" in denied.stderr
        assert regular.read_bytes() == b"unmodified native fixture"

        pair = ("--input-evdev", first, "--input-evdev", second)
        # Read both standard device IDs and independently snapshotted IDs
        # through actual translated MMIO, not direct fixture structure access.
        code = bytes.fromhex("ba f8 03 00 00")
        for address in (0xF0004000, 0xF0005000):
            code += b"\xbf" + struct.pack("<I", address)
            code += bytes.fromhex("8b 47 08 ee c6 87 00 01 00 00 03 8b 87 08 01 00 00 ee 8b 87 0c 01 00 00 ee")
        code += b"\xf4"
        code_image(kernel, code)
        attached = run(fixture, kernel, initrd, *pair)
        assert attached.returncode == 3 and attached.stdout == b"\x12\x19\x00\x12\x06\x01", attached
        snapshots = [json.loads(x) for x in attached.stderr.splitlines() if x.startswith(b"{\"event\":\"input_native_capabilities\"")]
        assert [x["index"] for x in snapshots] == [0, 1]
        assert [bytes.fromhex(x["path_hex"]).decode() for x in snapshots] == [first, second]
        assert [x["product"] for x in snapshots] == [256, 257]
        assert len(snapshots[0]["abs"]) == 2 and len(snapshots[1]["abs"]) == 1
        assert b"mmio=f0004000 irq=10" in attached.stderr and b"mmio=f0005000 irq=11" in attached.stderr

        # Emit the complete actual boot command line including the delimiter.
        custom = "custom -- init-argument"
        for paths, devices in ((pair[:2], "virtio_mmio.device=4K@0xf0004000:10"),
                               (pair, "virtio_mmio.device=4K@0xf0004000:10 virtio_mmio.device=4K@0xf0005000:11")):
            expected = (devices + " " + custom).encode()
            code = bytes.fromhex("ba f8 03 00 00 8b be 28 02 00 00 b9") + struct.pack("<I", len(expected))
            code += bytes.fromhex("8a 07 ee ff c7 ff c9 75 f7 f4")
            code_image(kernel, code)
            result = run(fixture, kernel, initrd, *paths, "--cmdline=" + custom)
            assert result.returncode == 3 and result.stdout == expected, result
        oversized = run(fixture, kernel, initrd, *pair, "--cmdline=" + "X" * 240)
        assert oversized.returncode == 2 and b"Command line exceeds" in oversized.stderr
        assert b"input_native_capabilities" not in oversized.stderr

        failed_second = run(fixture, kernel, initrd, "--input-evdev", first, "--input-evdev", "/missing")
        assert failed_second.returncode == 2 and not failed_second.stdout
        assert b"input-evdev index=0 polls=0" in failed_second.stderr
        assert b"Cannot attach explicitly" in failed_second.stderr
        assert initrd.read_bytes() == b"I"
    print("Replay input CLI: explicit paths, default dependency boundary, two standard translated MMIO devices, exact command lines, capability logs and failure cleanup PASS")


if __name__ == "__main__":
    main()
