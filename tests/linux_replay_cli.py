#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real replay CLI with a synthetic header and guest serial code."""
import pathlib
import struct
import subprocess
import sys
import tempfile

def image(long_rep=False):
    data = bytearray(4096)
    def put(offset, fmt, value):
        struct.pack_into("<" + fmt, data, offset, value)
    data[0x1f1] = 4
    put(0x1f4, "I", 96)
    put(0x1fe, "H", 0xaa55)
    data[0x200:0x206] = b"\xeb\x6aHdrS"
    put(0x206, "H", 0x20f)
    data[0x211] = 1
    put(0x22c, "I", 0x7fffffff)
    put(0x230, "I", 0x200000)
    data[0x234] = 1
    put(0x236, "H", 1)
    put(0x258, "Q", 0x1000000)
    put(0x260, "I", 0x200000)
    # Read command-line and initrd physical addresses from boot_params in RSI.
    # Emit their first bytes through COM1, then HLT. No Linux success marker.
    code = bytes.fromhex("ba f8 03 00 00 8b 86 28 02 00 00 8a 00 ee "
                         "8b 86 18 02 00 00 8a 00 ee f4")
    if long_rep:
        # 3073 STOSB elements span three internal yields; emit every byte.
        code = bytes.fromhex("b9 01 0c 00 00 bf 00 00 20 00 b0 5a f3 aa "
                             "ba f8 03 00 00 bf 00 00 20 00 b9 01 0c 00 00 "
                             "8a 07 ee ff c7 ff c9 75 f7") + code
    data[3072:3072 + len(code)] = code
    return data

def main():
    command = sys.argv[1:]
    assert command
    with tempfile.TemporaryDirectory() as temp:
        kernel = pathlib.Path(temp) / "synthetic"
        initrd = pathlib.Path(temp) / "initrd"
        kernel.write_bytes(image())
        initrd.write_bytes(b"I")
        # Invalid initrd files must fail before executing the valid synthetic guest.
        missing = pathlib.Path(temp) / "missing"
        empty = pathlib.Path(temp) / "empty"
        oversized = pathlib.Path(temp) / "oversized"
        # Invalid CLI arguments must be rejected before opening either input.
        invalid_numbers = ("", "-1", "+32", " 32", "32 ", "32\n", "0x20", "3.2",
                           "18446744073709551616", "18446744073709551648")
        invalid_args = [(value, "100", "reference") for value in (*invalid_numbers, "31", "1025")]
        invalid_args += [("32", value, "reference") for value in (*invalid_numbers, "0", "2000000001")]
        invalid_args += [("32", "100", mode) for mode in ("", "Reference", "native ", "unknown")]
        for mib, budget, mode in invalid_args:
            rejected = subprocess.run(command + [str(missing), str(missing), mib, budget, mode],
                                      capture_output=True, timeout=30)
            assert rejected.returncode == 2 and not rejected.stdout, (mib, budget, mode, rejected)
            assert b"Usage:" in rejected.stderr, rejected
        assert not missing.exists()
        empty.write_bytes(b"")
        with oversized.open("wb") as stream:
            stream.truncate(32 * 1024 * 1024 + 1)
        for invalid in (missing, empty, oversized):
            rejected = subprocess.run(command + [str(kernel), str(invalid), "32", "100", "reference"],
                                      capture_output=True, timeout=30)
            assert rejected.returncode == 2 and not rejected.stdout, (invalid, rejected)
            assert b"Unsupported or invalid relocatable bzImage/initrd" in rejected.stderr, rejected
        assert not missing.exists() and empty.stat().st_size == 0
        assert oversized.stat().st_size == 32 * 1024 * 1024 + 1
        # The kernel uses a distinct 128 MiB file input cap, not the RAM cap.
        oversized_kernel = pathlib.Path(temp) / "oversized-kernel"
        with oversized_kernel.open("wb") as stream:
            stream.truncate(128 * 1024 * 1024 + 1)
        for invalid in (missing, empty, oversized_kernel):
            rejected = subprocess.run(command + [str(invalid), str(initrd), "32", "100", "reference"],
                                      capture_output=True, timeout=30)
            assert rejected.returncode == 2 and not rejected.stdout, (invalid, rejected)
            assert b"Unsupported or invalid relocatable bzImage/initrd" in rejected.stderr, rejected
        assert not missing.exists() and empty.stat().st_size == 0
        assert oversized_kernel.stat().st_size == 128 * 1024 * 1024 + 1
        # Valid-sized input files can still describe an impossible guest layout.
        invalid_header = pathlib.Path(temp) / "invalid-header"
        bad_layouts = (
            (0x234, "B", 0, b"Unsupported or invalid relocatable bzImage/initrd"),
            (0x230, "I", 0, b"Unsupported or invalid relocatable bzImage/initrd"),
            (0x230, "I", 0x300000, b"Unsupported or invalid relocatable bzImage/initrd"),
            (0x260, "I", 1535, b"Unsupported or invalid relocatable bzImage/initrd"),
            (0x260, "I", 0x1000001, b"Kernel initialization extent exceeds guest RAM"),
            (0x230, "I", 0x2000000, b"Kernel initialization extent exceeds guest RAM"),
            (0x22c, "I", 0x11fffff, b"Initrd overlaps kernel extent or low reserved memory"),
        )
        for offset, fmt, value, diagnostic in bad_layouts:
            invalid = image()
            struct.pack_into("<" + fmt, invalid, offset, value)
            invalid_header.write_bytes(invalid)
            rejected = subprocess.run(command + [str(invalid_header), str(initrd), "32", "100", "reference"],
                                      capture_output=True, timeout=30)
            assert rejected.returncode == 2 and not rejected.stdout, (offset, value, rejected)
            assert diagnostic in rejected.stderr, (offset, value, rejected)
            assert invalid_header.read_bytes() == invalid and initrd.read_bytes() == b"I"
        # An inclusive maximum exactly at the kernel extent permits a one-byte initrd.
        adjacent = image()
        struct.pack_into("<I", adjacent, 0x22c, 0x1200000)
        invalid_header.write_bytes(adjacent)
        boundary = subprocess.run(command + [str(invalid_header), str(initrd), "32", "100", "reference"],
                                  capture_output=True, timeout=30)
        assert boundary.returncode == 3 and boundary.stdout == b"cI", boundary
        assert b"stop=guest halted until an eligible interrupt" in boundary.stderr, boundary
        run = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                             capture_output=True, timeout=30)
        assert run.returncode == 3, run.stderr
        assert run.stdout == b"cI", (run.stdout, run.stderr)
        assert b"stop=guest halted until an eligible interrupt" in run.stderr, run.stderr
        kernel.write_bytes(image(long_rep=True))
        repeated = subprocess.run(command + [str(kernel), str(initrd), "32", "20000", "reference"],
                                  capture_output=True, timeout=30)
        assert repeated.returncode == 3 and repeated.stdout == b"Z" * 3073 + b"cI", repeated
        assert b"stop=guest halted until an eligible interrupt" in repeated.stderr, repeated
        limited = subprocess.run(command + [str(kernel), str(initrd), "32", "4", "reference"],
                                 capture_output=True, timeout=30)
        assert limited.returncode == 3 and not limited.stdout, limited
        assert b"retired=4 " in limited.stderr and b"rcx=0000000000000000" in limited.stderr, limited
        unknown = image()
        unknown[3072:3075] = bytes.fromhex("49 0f 0b")
        kernel.write_bytes(unknown)
        stopped = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                 capture_output=True, timeout=30)
        assert stopped.returncode == 3 and not stopped.stdout, stopped
        assert b"stop=unsupported guest instruction" in stopped.stderr, stopped
        assert b"guest-bytes=490f0b" in stopped.stderr, stopped
        # PCI configuration address latch, absent vendor/device, ignored writes.
        pci = image()
        code = bytes.fromhex(
            "ba f8 0c 00 00 b8 03 12 34 80 ef ed " # address latch write/read
            "ba f8 03 00 00 ee "                  # masked low byte: 00
            "ba fc 0c 00 00 ed "                  # absent dword
            "ba f8 03 00 00 ee "                  # ff
            "ba fc 0c 00 00 31 c0 ef ed "         # ignored data write/read
            "ba f8 03 00 00 ee "                  # ff
            "ba fd 0c 00 00 ec "                  # byte at Cfd
            "ba f8 03 00 00 ee "                  # ff
            "ba fe 0c 00 00 66 ed "               # word at Cfe
            "ba f8 03 00 00 ee f4")               # ff, HLT
        pci[3072:3072 + len(code)] = code
        kernel.write_bytes(pci)
        empty_bus = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                   capture_output=True, timeout=30)
        assert empty_bus.returncode == 3 and empty_bus.stdout == bytes.fromhex("00 ff ff ff ff"), empty_bus
        assert b"stop=guest halted until an eligible interrupt" in empty_bus.stderr, empty_bus
        # Unrelated ports remain fail-closed.
        unknown_port = image()
        unknown_port[3072:3078] = bytes.fromhex("ba 34 12 00 00 ec")
        kernel.write_bytes(unknown_port)
        rejected_port = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                       capture_output=True, timeout=30)
        assert rejected_port.returncode == 3 and not rejected_port.stdout, rejected_port
        assert b"stop=guest port I/O fault" in rejected_port.stderr, rejected_port
        assert b"port=1234" in rejected_port.stderr, rejected_port
        kernel.write_bytes(b"invalid")
        reject = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                capture_output=True, timeout=30)
        assert reject.returncode == 2 and not reject.stdout, reject
    print("Direct bzImage entry, boot_params, initrd, COM1, HLT and rejection: PASS")

if __name__ == "__main__":
    main()
