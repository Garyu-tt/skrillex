#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise actual guest VirtIO transactions across LD16 RAM banks."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from linux_replay_cli import image

DISK, MEDIA = 0xf0000000, 0xf0001000
BUFFER = 0x40401000  # third RAM bank
SECTOR = 512
ISO_SECTOR = 16 * 2048 // SECTOR
DISK_SECTOR = 5


def guest(reopen, segmented=False):
    """Program both queues in guest code. No host-side device initialisation."""
    transfer = 2048 if segmented else SECTOR
    target = (1 << 32) // SECTOR - 1 if segmented else DISK_SECTOR
    code = bytearray(bytes.fromhex("ba f8 03 00 00"))  # EDX = COM1

    def point(base):
        code.extend(b"\xbf" + struct.pack("<I", base))  # mov edi, base

    def put(offset, value):
        code.extend(b"\xc7\x87" + struct.pack("<II", offset, value))

    def emit(offset):
        code.extend(b"\x8b\x87" + struct.pack("<I", offset) + b"\xee")

    # PD3 entry 384 covers the two adjacent VirtIO windows. The entry was
    # absent and neither virtual address has been touched by the guest yet.
    point(0x76000)
    put(384 * 8, DISK | 0x83)

    def attach(mmio, queue, features):
        point(mmio)
        for offset, value in ((0x70, 0), (0x70, 1), (0x70, 3),
                              (0x24, 1), (0x20, 1), (0x24, 0), (0x20, features),
                              (0x70, 11), (0x38, 8), (0x80, queue),
                              (0x90, queue + 0x100), (0xa0, queue + 0x200),
                              (0x44, 1), (0x70, 15)):
            put(offset, value)
        emit(0x70)
        if segmented and mmio == DISK:
            # Bits 31:24 of the capacity in sectors. 16 GiB gives 0x02.
            code.extend(bytes.fromhex("8b 87 00 01 00 00 c1 e8 18 ee"))

    def submit(mmio, queue, operation, sector, index):
        # Request and status live in the second bank. The payload lives in
        # the third bank. Every descriptor high dword starts zero.
        point(queue)
        put(0x300, operation)
        put(0x308, sector)
        put(0x310, 0xff)
        entries = [(queue + 0x300, 16, 1)]
        if operation != 4:
            entries.append((BUFFER, transfer, 3 if operation == 0 else 1))
        entries.append((queue + 0x310, 1, 2))
        for i, (address, length, flags) in enumerate(entries):
            put(i * 16, address)
            put(i * 16 + 8, length)
            put(i * 16 + 12, flags | ((i + 1) << 16))
        put(0x100, index << 16)  # ring entries all point at descriptor zero
        point(mmio)
        put(0x50, 0)
        emit(0x60)
        put(0x64, 1)
        emit(0x60)
        point(queue)
        emit(0x310)
        emit(0x202)  # used.idx

    mq, dq = 0x20208000, 0x20209000
    if reopen:
        attach(DISK, dq, 32)
        submit(DISK, dq, 0, target, 1)
        point(BUFFER)
        # Return the entire transfer through COM1. No host view of guest RAM.
        code.extend(b"\xb9" + struct.pack("<I", transfer) + bytes.fromhex("8a 07 ee ff c7 ff c9 75 f7"))
    else:
        attach(MEDIA, mq, 32)
        submit(MEDIA, mq, 0, ISO_SECTOR, 1)
        attach(DISK, dq, 512)
        submit(DISK, dq, 1, target, 1)
        submit(DISK, dq, 4, 0, 2)
    code.append(0xf4)
    raw = image()
    assert len(code) <= len(raw) - 3072
    raw[3072:3072+len(code)] = code
    return raw


def serial(reopen, payload, segmented=False):
    reply = bytes([1, 0, 0, 1])
    disk = b"\x0f" + (b"\x02" if segmented else b"") + reply
    return disk + payload if reopen else b"\x0f" + reply + disk + bytes([1, 0, 0, 2])


def exercise_peer(args, media, kernel, payload):
    # Two separate clients, one block service. The test service freezes the
    # scratch disk on FLUSH, detaches the ISO and starts a new generation.
    options = ["--segmented"] if args.segmented else []
    with subprocess.Popen([args.peer, media] + options, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as server:
        try:
            for reopen in (False, True):
                kernel.write_bytes(guest(reopen, args.segmented))
                size = 0 if reopen else media.stat().st_size
                client = subprocess.run(args.command + [str(kernel), str(size)] + options,
                                        stdin=server.stdout, stdout=server.stdin,
                                        stderr=subprocess.PIPE, timeout=90)
                diagnostic = client.stderr.splitlines()
                for line in diagnostic:
                    if not line.startswith(b"COM1="):
                        print(line.decode(errors="replace"))
                expected = serial(reopen, payload, args.segmented)
                output = [line[5:] for line in diagnostic if line.startswith(b"COM1=")]
                if client.returncode or output != [expected.hex().encode()]:
                    raise RuntimeError(f"storage client rc={client.returncode}, incorrect guest result")
                print(f"ISO bytes={size} serial bytes verified={len(expected)}")
            server.stdin.close()
            if server.wait(timeout=5) or server.stdout.read(1):
                raise RuntimeError("unclean block service shutdown")
        finally:
            if server.poll() is None:
                server.kill()
    print("LD16 hosted A57 and independent block service, sector readback: PASS")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--iso", type=Path, help="optional existing read-only ISO9660 image")
    p.add_argument("--peer", type=Path, help="separate LD16 block service test executable")
    p.add_argument("--segmented", action="store_true", help="cross the 4 GiB boundary of the peer's segmented disk")
    p.add_argument("mode", choices=("reference", "native"))
    p.add_argument("command", nargs=argparse.REMAINDER)
    args = p.parse_args()
    if not args.command:
        p.error("supply the replay command")
    if args.segmented and not args.peer:
        p.error("--segmented requires --peer")
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        kernel, initrd, disk = root / "kernel", root / "initrd", root / "scratch.raw"
        initrd.write_bytes(b"I")
        initial = bytes([0x5a]) * 4096
        disk.write_bytes(initial)
        media = args.iso
        if media is None:
            media = root / "test.iso"
            media.write_bytes(bytes(ISO_SECTOR * SECTOR) + b"\x01CD001\x01" +
                              bytes(range(256)) + bytes(2048 - 263))
        with media.open("rb") as f:
            f.seek(ISO_SECTOR * SECTOR)
            length = 2048 if args.segmented else SECTOR
            payload = f.read(length)
        assert len(payload) == length and payload[1:6] == b"CD001"
        if args.peer:
            if args.mode != "native":
                p.error("the independent service test uses the native LD16 session")
            return exercise_peer(args, media, kernel, payload)
        expected = bytearray(initial)
        expected[DISK_SECTOR*SECTOR:(DISK_SECTOR+1)*SECTOR] = payload
        for reopen in (False, True):
            kernel.write_bytes(guest(reopen))
            cmd = args.command + [str(kernel), str(initrd), "1536", "10000",
                                  args.mode, "--profile16"]
            cmd += [f"--disk-ro={disk}"] if reopen else [f"--media-ro={media}", f"--disk-rw={disk}"]
            result = subprocess.run(cmd, capture_output=True, timeout=90)
            print(args.mode, "reopen" if reopen else "copy", result.stderr.decode().strip())
            wanted = serial(reopen, payload)
            assert result.returncode == 3 and b"stop=guest halted" in result.stderr
            assert result.stdout == wanted, (result.stdout[:24].hex(), len(result.stdout))
            assert disk.read_bytes() == expected
            if reopen:
                assert b"virtio-media" not in result.stderr
                assert b"virtio-blk read=512 written=0 guest-flushes=0" in result.stderr
            else:
                assert b"virtio-media read=512 written=0" in result.stderr
                assert b"virtio-blk read=0 written=512 guest-flushes=1" in result.stderr
        print("LD16 guest read, write, flush and cold read-only reopen without media: PASS")


if __name__ == "__main__":
    main()
