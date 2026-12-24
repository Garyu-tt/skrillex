#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real replay CLI with a synthetic header and guest serial code."""
import pathlib
import struct
import subprocess
import sys
import tempfile

def image(long_rep=False, *, bit_rmw=False):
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
    if bit_rmw:
        # A zero qword spans two pages in the second 512 MiB bank. Early
        # HLT prevents the COM1 handoff if either instruction returns bad CF.
        code = bytes.fromhex("b8 1c 1f 20 20 "                 # base + 0xe0 = 0x20201ffc
                             "3e 48 0f ba a8 e0 00 00 00 00 " # DS BTS 0
                             "73 01 f4 "                     # JNC over HLT
                             "f0 48 0f ba b0 e0 00 00 00 00 " # LOCK BTR 0
                             "72 01 f4 ") + code             # JC over HLT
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
    usage = subprocess.run(command, capture_output=True, timeout=30)
    assert usage.returncode == 2 and not usage.stdout, usage
    assert b"--graphics-boot-budget" in usage.stderr, usage
    with tempfile.TemporaryDirectory() as temp:
        kernel = pathlib.Path(temp) / "synthetic"
        initrd = pathlib.Path(temp) / "initrd"
        kernel.write_bytes(image())
        initrd.write_bytes(b"I")
        run = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                             capture_output=True, timeout=30)
        assert run.returncode == 3, run.stderr
        assert run.stdout == b"cI", (run.stdout, run.stderr)
        assert b"stop=guest halted until an eligible interrupt" in run.stderr, run.stderr
        disk = pathlib.Path(temp) / "empty.raw"
        disk.write_bytes(bytes(4096))
        # The boot_params pointer, initrd placement and command line must
        # work with the same stub in both multi-region RAM layouts.
        for mib in ("1536", "3072"):
            profile = command + [str(kernel), str(initrd), mib, "100", "reference"]
            staged = subprocess.run(profile + ["--profile16", "--cmdline=Test",
                                               f"--disk-ro={disk}"], capture_output=True, timeout=30)
            assert staged.returncode == 3 and staged.stdout == b"vI", staged
            assert b"profile=16 ram-mib=" + mib.encode() in staged.stderr, staged
            refused = subprocess.run(profile, capture_output=True, timeout=30)
            assert refused.returncode == 2 and not refused.stdout, refused
        # From the guest read virtio magic, device ID and sector count via MMIO.
        probe = image()
        code = bytes.fromhex("ba f8 03 00 00 bf 00 00 00 f0 8b 07 ee "
                             "8b 47 08 ee 8b 87 00 01 00 00 ee f4")
        probe[3072:3072 + len(code)] = code
        kernel.write_bytes(probe)
        base = command + [str(kernel), str(initrd), "32", "100", "reference"]
        for mode in ("ro", "rw"):
            attached = subprocess.run(base + [f"--disk-{mode}={disk}"],
                                      capture_output=True, timeout=30)
            assert attached.returncode == 3 and attached.stdout == b"v\x02\x08", attached
            assert f"mode={mode} bytes=4096".encode() in attached.stderr, attached
            assert b"virtio-blk read=0 written=0 guest-flushes=0" in attached.stderr, attached
        for invalid in (["--disk-ro="], [f"--disk-rw={kernel}"],
                        [f"--disk-ro={disk}", f"--disk-rw={disk}"],
                        [f"--disk-rw={temp}/missing"], [f"--disk-ro={initrd}"]):
            denied = subprocess.run(base + invalid, capture_output=True, timeout=30)
            assert denied.returncode == 2 and not denied.stdout, denied
        assert not (pathlib.Path(temp) / "missing").exists()
        assert kernel.read_bytes() == probe and disk.read_bytes() == bytes(4096)
        # Probe both MMIO windows. Bit 5 is VIRTIO_BLK_F_RO.
        media = pathlib.Path(temp) / "media.iso"
        media.write_bytes(b"M" * 8192)
        code = bytes.fromhex("ba f8 03 00 00 bf 00 00 00 f0 8b 87 00 01 00 00 ee "
                             "8b 47 10 24 20 ee bf 00 10 00 f0 8b 87 00 01 00 00 ee "
                             "8b 47 10 24 20 ee f4")
        probe[3072:3072 + len(code)] = code
        kernel.write_bytes(probe)
        pair = subprocess.run(base + [f"--media-ro={media}", f"--disk-rw={disk}"],
                              capture_output=True, timeout=30)
        assert pair.returncode == 3 and pair.stdout == b"\x08\0\x10\x20", pair
        for path in (f"--disk-rw={media}", f"--media-ro={media}"):
            denied = subprocess.run(base + [f"--media-ro={media}", path],
                                    capture_output=True, timeout=30)
            assert denied.returncode == 2 and not denied.stdout, denied
        assert media.read_bytes() == b"M" * 8192
        # Route OUT2, enable RX, observe IIR, echo RBR and observe IIR again.
        uart = image()
        code = bytes.fromhex("ba fc 03 00 00 b0 08 ee ba f9 03 00 00 b0 01 ee "
                             "ba fa 03 00 00 ec ba f8 03 00 00 ee ec ee "
                             "ba fa 03 00 00 ec ba f8 03 00 00 ee f4")
        uart[3072:3072 + len(code)] = code
        kernel.write_bytes(uart)
        for options, expected in (([], b"\x01\x00\x01"), (["--serial-stdin"], b"\x04Z\x01")):
            echo = subprocess.run(base + options, input=b"Z", capture_output=True, timeout=30)
            assert echo.returncode == 3 and echo.stdout == expected, echo
        kernel.write_bytes(image())
        for accepted_budget in ("3101022432", "3200000000"):
            accepted = subprocess.run(
                command + [str(kernel), str(initrd), "32", accepted_budget, "reference"],
                capture_output=True, timeout=30)
            assert accepted.returncode == 3 and accepted.stdout == b"cI", accepted
            assert b"stop=guest halted until an eligible interrupt" in accepted.stderr, accepted
            assert b"-boot-budget retired-limit=" not in accepted.stderr, accepted
        # Both larger ceilings are explicit. Exercise the default call count
        # and both option orders with the real serial probe and normal HLT.
        for flag, limit, calls in (("--extended-boot-budget", 8000000000, 1100000),
                                   ("--graphics-boot-budget", 720000000000, 99000000)):
            cap = f"--max-calls={calls}"
            expected = (f"{flag[2:]} retired-limit={limit} call-limit={calls} "
                        f"requested={limit} max-calls={calls}").encode()
            for options in ([flag], [cap, flag], [flag, cap]):
                run = subprocess.run(
                    command + [str(kernel), str(initrd), "32", str(limit), "reference"] + options,
                    capture_output=True, timeout=30)
                assert run.returncode == 3 and run.stdout == b"cI", run
                assert run.stderr.splitlines().count(expected) == 1, run
                assert b"stop=guest halted until an eligible interrupt" in run.stderr, run
        # A slower retired clock is explicit, bounded and only for the
        # divided LD16 clock; without --profile16 it must be refused.
        refused = subprocess.run(
            command + [str(kernel), str(initrd), "32", "100", "reference", "--tick-cycles=256"],
            capture_output=True, timeout=30)
        assert refused.returncode != 3 and b"Usage:" in refused.stderr, refused
        for rejected_args in (
                ["3200000001", "reference"],
                ["18446744073709551616", "reference"],
                ["100", "reference", "--max-calls=0"],
                ["100", "reference", "--max-calls=440001"],
                ["8000000000", "reference"],
                ["8000000001", "reference", "--extended-boot-budget"],
                ["100", "reference", "--extended-boot-budget", "--max-calls=1100001"],
                ["100", "reference", "--extended-boot-budget", "--extended-boot-budget"],
                ["12000000000", "reference"],
                ["12000000000", "reference", "--extended-boot-budget"],
                ["720000000001", "reference", "--graphics-boot-budget"],
                ["100", "reference", "--max-calls=1650000"],
                ["100", "reference", "--max-calls=1650000", "--extended-boot-budget"],
                ["100", "reference", "--graphics-boot-budget", "--max-calls=99000001"],
                ["100", "reference", "--max-calls=99000001", "--graphics-boot-budget"],
                ["100", "reference", "--graphics-boot-budget", "--max-calls=0"],
                ["100", "reference", "--max-calls=1", "--graphics-boot-budget", "--max-calls=1"],
                ["100", "reference", "--graphics-boot-budget", "--graphics-boot-budget"],
                ["100", "reference", "--graphics-boot-budget", "--extended-boot-budget"],
                ["100", "reference", "--extended-boot-budget", "--graphics-boot-budget"],
                ["100", "reference", "--progress=0"],
                ["100", "reference", "--progress=101"],
                ["100", "reference", "--max-calls=1", "--max-calls=2"],
                ["100", "reference", "--progress=1", "--progress=2"],
                ["100", "reference", "--unknown=1"],
                ["100", "reference", "--serial-stdin", "--serial-stdin"],
                ["100", "reference", "--profile16"],
                ["100", "reference", "--cmdline=X", "--cmdline=Y"],
                ["100", "reference", "--cmdline=" + "A" * 4096],
        ):
            rejected = subprocess.run(
                command + [str(kernel), str(initrd), "32"] + rejected_args,
                capture_output=True, timeout=30)
            assert rejected.returncode == 2 and not rejected.stdout, rejected
        kernel.write_bytes(image(long_rep=True))
        repeated = subprocess.run(command + [str(kernel), str(initrd), "32", "20000", "reference"],
                                  capture_output=True, timeout=30)
        assert repeated.returncode == 3 and repeated.stdout == b"Z" * 3073 + b"cI", repeated
        assert b"stop=guest halted until an eligible interrupt" in repeated.stderr, repeated
        call_limited = subprocess.run(
            command + [str(kernel), str(initrd), "32", "20000", "reference",
                       "--max-calls=1"], capture_output=True, timeout=30)
        assert call_limited.returncode == 3 and not call_limited.stdout, call_limited
        assert b"retired=3 " in call_limited.stderr, call_limited
        assert b"calls=1 " in call_limited.stderr, call_limited
        assert b"runner-call limit reached" in call_limited.stderr, call_limited
        # Selecting the larger ceiling must not bypass an explicitly smaller
        # call or retirement budget, including a yielded REP instruction.
        for flag in ("--extended-boot-budget", "--graphics-boot-budget"):
            for options in ([flag, "--max-calls=1"], ["--max-calls=1", flag]):
                capped = subprocess.run(
                    command + [str(kernel), str(initrd), "32", "20000", "reference"] + options,
                    capture_output=True, timeout=30)
                assert capped.returncode == 3 and not capped.stdout, capped
                assert b"retired=3 " in capped.stderr and b"calls=1 " in capped.stderr, capped
                assert b"runner-call limit reached" in capped.stderr, capped
        progress = subprocess.run(
            command + [str(kernel), str(initrd), "32", "20000", "reference",
                       "--max-calls=440000", "--progress=1"],
            capture_output=True, timeout=30)
        assert progress.returncode == 3 and progress.stdout == b"Z" * 3073 + b"cI", progress
        progress_lines = [line for line in progress.stderr.splitlines()
                          if line.startswith(b"progress ")]
        assert progress_lines == [
            b"progress retired=3 calls=1 rip=000000000100020c",
            b"progress retired=8195 calls=4 rip=0000000001000222",
            b"progress retired=15380 calls=5 rip=000000000100023e",
        ], progress.stderr
        for options in ([], ["--extended-boot-budget"], ["--graphics-boot-budget"]):
            limited = subprocess.run(
                command + [str(kernel), str(initrd), "32", "4", "reference"] + options,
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
        # Completing the high-byte OUT consumes one tick of the new count.
        # The next OUT latches 3, which must survive until the IN.
        pit = image()
        pit_code = bytes.fromhex("b0 34 e6 43 b0 04 e6 40 31 c0 e6 40 "
                                 "e6 43 e4 40 ba f8 03 00 00 ee f4")
        pit[3072:3072 + len(pit_code)] = pit_code
        kernel.write_bytes(pit)
        timer = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                               capture_output=True, timeout=30)
        assert timer.returncode == 3 and timer.stdout == bytes([3]), timer
        assert b"stop=guest halted until an eligible interrupt" in timer.stderr, timer
        # A timer already pending or due in 97 ticks can wake STI/HLT.
        # At a cap no interrupt entry, clock advance or wake may be committed.
        for mask, reload in ((0xfe, 1), (0xfe, 100), (0xff, 100)):
            halted = image()
            ops = bytes.fromhex(f"b0 {mask:02x} e6 21 b0 10 e6 43 b0 {reload:02x} e6 40 fb f4")
            halted[3072:3072 + len(ops)] = ops
            kernel.write_bytes(halted)
            for budget, cap in ((100, 1), (8, 2), (100, 2)):
                run = subprocess.run(command + [str(kernel), str(initrd), "32", str(budget),
                                     "reference", f"--max-calls={cap}"],
                                     capture_output=True, timeout=30)
                assert run.returncode == 3 and not run.stdout and b"retired=8 " in run.stderr, run
                if mask == 0xff:
                    assert b"stop=guest halted until an eligible interrupt" in run.stderr, run
                elif cap == 1 or budget == 8:
                    assert b"stop=guest instruction budget exhausted" in run.stderr, run
                    assert (b"runner-call limit reached" in run.stderr) == (cap == 1), run
                else:
                    # No IDT is installed by this fixture. Prove the CPU tried to wake.
                    assert b"stop=guest interrupt or segment fault" in run.stderr, run
                    assert (b"pending-wakes=1" if reload == 1 else b"idle-ticks=97") in run.stderr, run
                    continue
                assert b"calls=1 " in run.stderr and b"wakes=" not in run.stderr, run
        # Read the CMOS through the guest index/data ports and emit AL via COM1.
        def rtc_read(*indices):
            return b"".join(bytes((0xb0, index, 0xe6, 0x70, 0xe4, 0x71, 0xee))
                            for index in indices)

        def rtc_write(index, value):
            return bytes((0xb0, index, 0xe6, 0x70, 0xb0, value, 0xe6, 0x71))

        def io_guest(ops, expected=b"", fault_port=None):
            guest = image()
            code = bytes.fromhex("ba f8 03 00 00") + ops + b"\xf4"
            guest[3072:3072 + len(code)] = code
            kernel.write_bytes(guest)
            result = subprocess.run(base, capture_output=True, timeout=30)
            assert result.returncode == 3 and result.stdout == expected, result
            if fault_port is None:
                assert b"stop=guest halted until an eligible interrupt" in result.stderr, result
            else:
                assert b"stop=guest port I/O fault" in result.stderr, result
                assert f"port={fault_port:04x}".encode() in result.stderr, result

        # 2024-01-01 Monday, midnight in 24-hour BCD, status A-D, century.
        io_guest(rtc_read(0x80, *range(1, 0x0e), 0x32),
                 bytes.fromhex("00 00 00 00 00 00 02 01 01 24 26 02 00 80 20"))
        # Bit 7 controls NMI masking and must never become an address bit.
        # A byte OUT to the legacy delay port must preserve the index latch.
        io_guest(rtc_write(0xff, 0xa5) + bytes.fromhex("e6 ed e4 71 ee")
                 + rtc_read(0x7f) + rtc_write(0x7f, 0x5a) + rtc_read(0xff),
                 bytes.fromhex("a5 a5 5a"))
        # Reprogram the controls, set the clock under SET, then release SET.
        io_guest((rtc_write(0x0a, 0x26) + rtc_write(0x0b, 0x02)) * 2
                 + rtc_read(0x0a, 0x0b) + rtc_write(0x8b, 0x82) + rtc_read(0x0b)
                 + rtc_write(0x00, 0x56) + rtc_write(0x02, 0x34) + rtc_write(0x04, 0x12)
                 + rtc_read(0x00, 0x02, 0x04) + rtc_write(0x0b, 0x02)
                 + rtc_read(0x0b, 0x80, 0x82, 0x84),
                 bytes.fromhex("26 02 82 56 34 12 02 56 34 12"))
        for port, op in (
                (0x70, "e4 70"), (0x70, "66 e7 70"), (0x70, "e7 70"),
                (0x71, "66 e5 71"), (0x71, "e5 71"), (0x71, "66 e7 71"),
                (0x71, "e7 71"), (0xed, "e4 ed"), (0xed, "66 e7 ed")):
            io_guest(bytes.fromhex(op), fault_port=port)
        # SET inhibits updates. It is not a write-enable latch.
        io_guest(rtc_write(0x00, 0x12) + rtc_read(0x00), b"\x12")
        # Only the byte read back and retransmitted after leaving loopback
        # belongs to the external console. A leaked THR write yields Q NUL.
        io_guest(bytes.fromhex("ba fc 03 00 00 b0 10 ee ba f8 03 00 00 b0 51 ee "
                               "ec 88 c3 ba fc 03 00 00 31 c0 ee ba f8 03 00 00 88 d8 ee"),
                 b"Q")
        # The absent Super I/O ignores byte writes and reads back 0xff.
        # IN/OUT with an immediate port leaves DX pointing at COM1.
        for port in (0x2e, 0x2f, 0x4e, 0x4f):
            io_guest(bytes((0xb0, 0x87, 0xe6, port, 0xe4, port, 0xee)), b"\xff")
            for op in (b"\x66\xe5", b"\x66\xe7", b"\xe5", b"\xe7"):
                io_guest(op + bytes((port,)), fault_port=port)
        for port in (0x2d, 0x30, 0x4d, 0x50):
            for op in (0xe4, 0xe6):
                io_guest(bytes((op, port)), fault_port=port)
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
        # Check all four bytes of the address latch, and of absent dword/word
        # reads, rather than observing only AL. Reserved bits must read zero.
        full = image()
        emit4 = bytes.fromhex("ba f8 03 00 00 ee c1 e8 08 ee c1 e8 08 ee c1 e8 08 ee")
        emit2 = bytes.fromhex("ba f8 03 00 00 ee c1 e8 08 ee")
        code = (bytes.fromhex("ba f8 0c 00 00 ed") + emit4
                + bytes.fromhex("ba f8 0c 00 00 b8 ff ff ff ff ef ed") + emit4
                + bytes.fromhex("ba fc 0c 00 00 ed") + emit4
                + bytes.fromhex("ba fe 0c 00 00 66 ed") + emit2
                + bytes.fromhex("f4"))
        full[3072:3072 + len(code)] = code
        kernel.write_bytes(full)
        full_bus = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                  capture_output=True, timeout=30)
        assert full_bus.returncode == 3, full_bus
        assert full_bus.stdout == bytes.fromhex("00 00 00 00 fc ff ff 80 ff ff ff ff ff ff"), full_bus
        assert b"stop=guest halted until an eligible interrupt" in full_bus.stderr, full_bus
        # Disabled configuration data ports are unmapped, even after an enabled latch.
        for setup in ("", "ba f8 0c 00 00 b8 00 12 34 80 ef b8 00 12 34 00 ef"):
            for port, opcode in ((0xcfc, "ed"), (0xcfe, "66 ed"), (0xcff, "ec"),
                                 (0xcfc, "ef"), (0xcfe, "66 ef"), (0xcff, "ee")):
                disabled = image()
                code = (bytes.fromhex(setup) + b"\xba" + struct.pack("<I", port)
                        + bytes.fromhex(opcode + " f4"))
                disabled[3072:3072 + len(code)] = code
                kernel.write_bytes(disabled)
                rejected = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                          capture_output=True, timeout=30)
                assert rejected.returncode == 3 and not rejected.stdout, rejected
                assert b"stop=guest port I/O fault" in rejected.stderr, rejected
                assert f"port={port:04x}".encode() in rejected.stderr, rejected
        # Enabled data ports still reject misaligned/cross-window accesses;
        # the address latch is only mapped for dword accesses.
        for port, width in ((0xcf8, 2), (0xcfb, 2), (0xcf9, 4), (0xcfa, 4),
                            (0xcfb, 4), (0xcfd, 2), (0xcfd, 4),
                            (0xcfe, 4), (0xcff, 2), (0xcff, 4)):
            for opcode in ({1: "ec", 2: "66 ed", 4: "ed"}[width],
                           {1: "ee", 2: "66 ef", 4: "ef"}[width]):
                invalid = image()
                code = (bytes.fromhex("ba f8 0c 00 00 b8 00 12 34 80 ef")
                        + b"\xba" + struct.pack("<I", port) + bytes.fromhex(opcode + " f4"))
                invalid[3072:3072 + len(code)] = code
                kernel.write_bytes(invalid)
                rejected = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                          capture_output=True, timeout=30)
                assert rejected.returncode == 3 and not rejected.stdout, rejected
                assert b"stop=guest port I/O fault" in rejected.stderr, rejected
                assert f"port={port:04x}".encode() in rejected.stderr, rejected
        # Type-1 init and type-2 absence are separate from the dword latch.
        probe_pci = image()
        code = bytes.fromhex(
            "ba fb 0c 00 00 b0 01 ee "          # type-1 probe strobe
            "ba f8 0c 00 00 b8 00 00 00 80 ef " # set dword latch
            "ba fc 0c 00 00 66 ed "              # nonexistent vendor -> 0xffff
            "ba f8 03 00 00 ee c1 e8 08 ee "
            "ba fb 0c 00 00 31 c0 ee "          # type-2 probe strobe
            "ba f8 0c 00 00 ee ba fa 0c 00 00 ee "
            "ba f8 0c 00 00 ec "                 # type 2 open bus -> 0xff
            "ba f8 03 00 00 ee "
            "ba f8 0c 00 00 ed c1 e8 18 "        # dword latch unchanged -> 0x80
            "ba f8 03 00 00 ee f4")
        probe_pci[3072:3072 + len(code)] = code
        kernel.write_bytes(probe_pci)
        result = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                capture_output=True, timeout=30)
        assert result.returncode == 3 and result.stdout == bytes.fromhex("ff ff ff 80"), result
        assert b"stop=guest halted until an eligible interrupt" in result.stderr, result
        for port,value in ((0xcf8,1),(0xcfa,1),(0xcfb,2)):
            bad = image()
            code = b"\xba" + struct.pack("<I", port) + bytes((0xb0,value,0xee,0xf4))
            bad[3072:3072 + len(code)] = code
            kernel.write_bytes(bad)
            result = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                    capture_output=True, timeout=30)
            assert b"stop=guest port I/O fault" in result.stderr and not result.stdout, result
        for op, absent in (("e4 87", True), ("e6 87", False), ("e4 64", True), ("e4 60", True),
                           ("e6 64", False), ("e6 60", False), ("e4 63", False),
                           ("ba 87 00 00 00 66 ed", False), ("e4 86", False)):
            # Send the probe byte to COM1 through DX (port 0x3f8).
            code = bytes.fromhex(op+" ba f8 03 00 00 ee f4")
            dma_probe = image()
            dma_probe[3072:3072 + len(code)] = code
            kernel.write_bytes(dma_probe)
            outcome = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                     capture_output=True, timeout=30)
            assert outcome.returncode == 3, outcome
            if absent:
                assert outcome.stdout == b"\xff" and b"guest halted" in outcome.stderr, outcome
            else:
                assert not outcome.stdout and b"guest port I/O fault" in outcome.stderr, outcome
        for port in (0x2f9,0x3e9,0x2e9,0x2e7,0x300):
            uart = image()
            code = b"\xba" + struct.pack("<I",port) + bytes.fromhex("31 c0 ee ec ba f8 03 00 00 ee f4")
            uart[3072:3072+len(code)] = code
            kernel.write_bytes(uart)
            res = subprocess.run(command + [str(kernel),str(initrd),"32","100","reference"],
                                 capture_output=True,timeout=30)
            if port in (0x2e7,0x300):
                assert res.returncode==3 and not res.stdout and b"guest port I/O fault" in res.stderr,res
            else:
                assert res.returncode==3 and res.stdout==b"\xff" and b"guest halted" in res.stderr,res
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
    print("Direct bzImage entry, boot_params, initrd, COM1, PIT, CMOS, HLT and rejection: PASS")

if __name__ == "__main__":
    main()
