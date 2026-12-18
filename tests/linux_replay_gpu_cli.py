#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hosted software control for real runner wiring; no Linux boot claim."""
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image


def run(binary, kernel, initrd, *options):
    environment = dict(os.environ, LIBGL_ALWAYS_SOFTWARE="1")
    return subprocess.run([binary, str(kernel), str(initrd), "32", "1000", "reference", *options],
                          env=environment, capture_output=True, timeout=30)


def main():
    plain, graphics, combined = sys.argv[1:]
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        kernel, initrd = root / "synthetic", root / "initrd"
        kernel.write_bytes(image())
        initrd.write_bytes(b"I")
        for binary in (plain, graphics, combined):
            default = run(binary, kernel, initrd)
            assert default.returncode == 3 and default.stdout == b"cI", default
            assert b'"host_gpu"' not in default.stderr and b"net-user libslirp=" not in default.stderr
        denied = run(plain, kernel, initrd, "--gpu-virgl=gl")
        assert denied.returncode == 2 and not denied.stdout and b'"host_gpu"' not in denied.stderr
        for options in (("--gpu-software-test",), ("--gpu-device=0",),
                        ("--gpu-virgl=vk",), ("--gpu-virgl=gl", "--gpu-virgl=gles"),
                        ("--gpu-virgl=gl", "--gpu-device=64"),
                        ("--gpu-virgl=gl", "--gpu-device=0", "--gpu-device=0"),
                        ("--gpu-virgl=gl", "--gpu-software-test", "--gpu-software-test")):
            invalid = run(graphics, kernel, initrd, *options)
            assert invalid.returncode == 2 and not invalid.stdout and b'"host_gpu"' not in invalid.stderr, invalid
        # This control deliberately selects Mesa's software device. It must not
        # pass the default hardware gate, and must fail before guest entry.
        refused = run(graphics, kernel, initrd, "--gpu-virgl=gl")
        assert refused.returncode == 2 and not refused.stdout, refused
        assert b"software_device_rejected" in refused.stderr or b"software_renderer_rejected" in refused.stderr
        for api in ("gl", "gles"):
            result = run(graphics, kernel, initrd, f"--gpu-virgl={api}", "--gpu-software-test",
                         "--cmdline=custom -- init-argument")
            assert result.returncode == 3 and result.stdout == b"vI", result
            assert b"connected-scanouts=0 capsets=2" in result.stderr
            assert b"gpu-virgl close-ok=1" in result.stderr
            assert b"software-test=1 software-renderer=1" in result.stderr
        disk, media = root / "disk.raw", root / "media.raw"
        disk.write_bytes(bytes(4096)); media.write_bytes(b"M" * 4096)
        data = image()
        # Guest code observes four distinct standard device IDs; GPU config
        # exposes one disconnected output slot and two real renderer capsets.
        code = bytes.fromhex("ba f8 03 00 00")
        for address in (0xF0000000, 0xF0001000, 0xF0002000, 0xF0003000):
            code += b"\xbf" + struct.pack("<I", address) + bytes.fromhex("8b 47 08 ee")
        code += bytes.fromhex("8b 87 08 01 00 00 ee 8b 87 0c 01 00 00 ee f4")
        data[3072:3072 + len(code)] = code
        kernel.write_bytes(data)
        result = run(combined, kernel, initrd, "--net-user", "--gpu-virgl=gl", "--gpu-software-test",
                     f"--disk-ro={disk}", f"--media-ro={media}")
        assert result.returncode == 3 and result.stdout == b"\x02\x02\x01\x10\x01\x02", result
        assert b"virtio_mmio.device=512@0xf0003000:9" in result.stderr
        assert b"virtio_mmio.device=512@0xf0002000:7" in result.stderr
        assert b"gpu-virgl close-ok=1" in result.stderr
        assert disk.read_bytes() == bytes(4096) and media.read_bytes() == b"M" * 4096
    print("Replay GPU opt-in, software rejection, GL/GLES, four MMIO windows, host/guest log separation and native cleanup: PASS")


if __name__ == "__main__":
    main()
