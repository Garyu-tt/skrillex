#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Probe opt-in real replay wiring; synthetic code is not a Linux boot claim."""
import datetime
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image


def run(binary, kernel, initrd, *options):
    return subprocess.run([binary, str(kernel), str(initrd), "32", "1000", "reference", *options],
                          capture_output=True, timeout=30)


def with_code(kernel, code):
    data = image()
    data[3072:3072 + len(code)] = code
    kernel.write_bytes(data)


def main():
    plain, network = sys.argv[1:]
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        kernel, initrd = root / "synthetic", root / "initrd"
        kernel.write_bytes(image())
        initrd.write_bytes(b"I")
        denied = run(plain, kernel, initrd, "--net-user")
        assert denied.returncode == 2 and not denied.stdout and b"net-user libslirp=" not in denied.stderr
        normal = run(plain, kernel, initrd)
        assert normal.returncode == 3 and normal.stdout == b"cI" and b"rtc-host" not in normal.stderr
        default = run(network, kernel, initrd)
        assert default.returncode == 3 and default.stdout == normal.stdout and b"net-user" not in default.stderr
        added = run(network, kernel, initrd, "--net-user", "--cmdline=custom -- init-argument")
        assert added.returncode == 3 and added.stdout == b"vI" and b"libslirp=" in added.stderr

        # Distinct MMIO windows expose two block devices and the network ID.
        disk, media = root / "disk.raw", root / "media.raw"
        disk.write_bytes(bytes(4096)); media.write_bytes(b"M" * 4096)
        code = bytes.fromhex("ba f8 03 00 00")
        for address in (0xF0000000, 0xF0001000, 0xF0002000):
            code += b"\xbf" + struct.pack("<I", address) + bytes.fromhex("8b 47 08 ee")
        code += bytes.fromhex("8a 87 00 01 00 00 ee 66 8b 87 06 01 00 00 ee f4")
        with_code(kernel, code)
        result = run(network, kernel, initrd, "--net-user", f"--disk-ro={disk}", f"--media-ro={media}")
        assert result.returncode == 3 and result.stdout == b"\x02\x02\x01\x02\x01", result
        assert b"virtio_mmio.device=512@0xf0002000:7" in result.stderr
        assert disk.read_bytes() == bytes(4096) and media.read_bytes() == b"M" * 4096

        # The default deterministic CMOS year stays 2024. The explicit UTC
        # option updates it through the real CMOS device, with a receipt.
        with_code(kernel, bytes.fromhex("b0 09 e6 70 e4 71 ba f8 03 00 00 ee f4"))
        deterministic = run(plain, kernel, initrd)
        assert deterministic.returncode == 3 and deterministic.stdout == b"\x24", deterministic
        before = datetime.datetime.now(datetime.timezone.utc).year % 100
        current = run(network, kernel, initrd, "--rtc-host")
        after = datetime.datetime.now(datetime.timezone.utc).year % 100
        allowed = {bytes((n // 10 * 16 + n % 10,)) for n in (before, after)}
        assert current.returncode == 3 and current.stdout in allowed and b"rtc-host utc=" in current.stderr, current
        assert b"net-user libslirp=" not in current.stderr
        for options in (("--net-user", "--net-user"), ("--rtc-host", "--rtc-host"), ("--net-user=yes",)):
            invalid = run(network, kernel, initrd, *options)
            assert invalid.returncode == 2 and not invalid.stdout, invalid
    print("Replay opt-in libslirp wiring, three distinct MMIO devices, default/host UTC and duplicate rejection: PASS")


if __name__ == "__main__":
    main()
