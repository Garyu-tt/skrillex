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
        # Program PIT0 via the replay port bus and read back its latched count.
        pit = image()
        pit_code = bytes.fromhex("b0 34 e6 43 b0 04 e6 40 31 c0 e6 40 "
                                 "e6 43 e4 40 ba f8 03 00 00 ee f4")
        pit[3072:3072 + len(pit_code)] = pit_code
        kernel.write_bytes(pit)
        timer = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                               capture_output=True, timeout=30)
        assert timer.returncode == 3 and timer.stdout == bytes([4]), timer
        assert b"stop=guest halted until an eligible interrupt" in timer.stderr, timer
        # Read a reproducible RTC snapshot through the guest index/data ports.
        rtc = image()
        indices = (0x80, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x32)
        code = bytes.fromhex("ba f8 03 00 00") + b"".join(
            bytes((0xb0, index, 0xe6, 0x70, 0xe4, 0x71, 0xee)) for index in indices
        ) + b"\xf4"
        rtc[3072:3072 + len(code)] = code
        kernel.write_bytes(rtc)
        rtc_read = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                  capture_output=True, timeout=30)
        assert rtc_read.returncode == 3, rtc_read
        assert rtc_read.stdout == bytes.fromhex("00 00 00 00 00 00 02 01 01 24 26 02 00 80 20"), rtc_read
        assert b"stop=guest halted until an eligible interrupt" in rtc_read.stderr, rtc_read
        for port, op in (
            (0x70, "e4 70"), (0x70, "66 e7 70"), (0x71, "e7 71"), (0x71, "e6 71"),
            (0x71, "b0 7f e6 70 e4 71"),
        ):
            code = bytes.fromhex(op + " f4")
            rejected_rtc = image()
            rejected_rtc[3072:3072 + len(code)] = code
            kernel.write_bytes(rejected_rtc)
            fault = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                   capture_output=True, timeout=30)
            assert fault.returncode == 3 and not fault.stdout, fault
            assert b"stop=guest port I/O fault" in fault.stderr, fault
            assert f"port={port:04x}".encode() in fault.stderr, fault
        for index,value,allowed in ((0x0a,0x26,True),(0x0b,2,True),(0x0a,0x27,False),(0x0b,0x42,False),(0x00,0,False)):
            rtc_ctl = image()
            code = bytes((0xb0,index,0xe6,0x70,0xb0,value,0xe6,0x71,0xe4,0x71)) + bytes.fromhex("ba f8 03 00 00 ee f4")
            rtc_ctl[3072:3072+len(code)] = code
            kernel.write_bytes(rtc_ctl)
            check = subprocess.run(command + [str(kernel),str(initrd),"32","100","reference"],
                                   capture_output=True,timeout=30)
            if allowed:
                assert check.returncode==3 and check.stdout==bytes([value]) and b"guest halted" in check.stderr,check
            else:
                assert check.returncode==3 and not check.stdout and b"guest port I/O fault" in check.stderr,check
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
        # Both immediate and DX forms of byte output to 0xed are delays.
        # Their payload does not appear on the serial port.
        delay = image()
        code = bytes.fromhex("b0 5a e6 ed ba ed 00 00 00 ee b0 49 e6 80 "
                             "ba f8 03 00 00 ee f4")
        delay[3072:3072 + len(code)] = code
        kernel.write_bytes(delay)
        delay_result = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                      capture_output=True, timeout=30)
        assert delay_result.returncode == 3 and delay_result.stdout == b"I", delay_result
        assert b"stop=guest halted until an eligible interrupt" in delay_result.stderr, delay_result
        for op in ("e4 ed", "66 e7 ed", "e7 ed"):
            invalid_delay = image()
            code = bytes.fromhex(op + " f4")
            invalid_delay[3072:3072 + len(code)] = code
            kernel.write_bytes(invalid_delay)
            fault = subprocess.run(command + [str(kernel), str(initrd), "32", "100", "reference"],
                                   capture_output=True, timeout=30)
            assert fault.returncode == 3 and not fault.stdout, fault
            assert b"stop=guest port I/O fault" in fault.stderr and b"port=00ed" in fault.stderr, fault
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
