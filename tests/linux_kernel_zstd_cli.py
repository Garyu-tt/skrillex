#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic loader witnesses, not a Linux boot or hardware acceptance test."""
import ctypes
import ctypes.util
import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile

from linux_replay_cli import image

MIB = 1024 * 1024
BASE = 16 * MIB


def elf_fixture():
    data = bytearray(8 * MIB + 256)
    data[:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HHIQQQIHHHHHH", data, 16, 2, 62, 1, BASE + 0x90,
                     64, 0, 0, 64, 56, 4, 0, 0, 0)
    physical = [BASE, BASE + 2 * MIB, BASE + 4 * MIB + 4096, BASE + 6 * MIB]
    for i, address in enumerate(physical):
        offset = (i + 1) * 2 * MIB
        virtual = 0 if i == 2 else 0xffffffff81000000 + i * 2 * MIB
        struct.pack_into("<IIQQQQQQ", data, 64 + i * 56, 1,
                         5 if i == 0 else 7 if i == 3 else 6,
                         offset, virtual, address, 256, 288, 2 * MIB)
        data[offset:offset + 256] = bytes([65 + i]) * 256
    # ELF entry emits E, then actual boot_params command/initrd first bytes,
    # all other physical PT_LOAD tags, and zero-filled BSS through guest loads.
    code = bytes.fromhex("ba f8 03 00 00 b0 45 ee "
                         "8b 86 28 02 00 00 8a 00 ee "
                         "8b 86 18 02 00 00 8a 00 ee")
    for address in physical[1:] + [physical[-1] + 256]:
        code += b"\xbf" + struct.pack("<I", address) + bytes.fromhex("8a 07 ee")
    code += b"\xf4"
    data[2 * MIB + 0x90:2 * MIB + 0x90 + len(code)] = code
    return data


def compressor():
    lib = ctypes.CDLL(ctypes.util.find_library("zstd"))
    lib.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
    lib.ZSTD_compressBound.restype = ctypes.c_size_t
    lib.ZSTD_compress.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
    lib.ZSTD_compress.restype = ctypes.c_size_t
    lib.ZSTD_isError.argtypes = [ctypes.c_size_t]
    lib.ZSTD_isError.restype = ctypes.c_uint

    def compress(data):
        source = bytes(data)
        out = ctypes.create_string_buffer(lib.ZSTD_compressBound(len(source)))
        count = lib.ZSTD_compress(out, len(out), source, len(source), 1)
        assert not lib.ZSTD_isError(count)
        return out.raw[:count]

    return compress


def bz_fixture(payload):
    data = image()
    at = 2560 + 1024
    end = (at + len(payload) + 15) & ~15
    data.extend(bytes(max(0, end - len(data))))
    data[at:at + len(payload)] = payload
    struct.pack_into("<I", data, 0x1f4, (end - 2560) // 16)
    struct.pack_into("<II", data, 0x248, 1024, len(payload))
    struct.pack_into("<I", data, 0x260, 16 * MIB)
    return bytes(data)


def main():
    normal, optional = sys.argv[1:]
    compress = compressor()
    elf = elf_fixture()
    frame = compress(elf)
    payload = frame + struct.pack("<I", len(elf))
    fixture = bz_fixture(payload)
    with tempfile.TemporaryDirectory() as name:
        directory = pathlib.Path(name)
        kernel = directory / "synthetic-bzImage"
        initrd = directory / "initrd"
        initrd.write_bytes(b"I")

        def run(executable, data, options, mib="64"):
            kernel.write_bytes(data)
            result = subprocess.run([executable, str(kernel), str(initrd), mib,
                                     "200", "reference", *options],
                                    capture_output=True, timeout=30)
            assert kernel.read_bytes() == data and initrd.read_bytes() == b"I"
            return result

        # Existing bzImage path keeps its original output in both targets.
        for executable in [normal, optional]:
            result = run(executable, bytes(image()), [])
            assert result.returncode == 3 and result.stdout == b"cI", result
            assert b"native-kernel-zstd library=" not in result.stderr

        flag = ["--native-kernel-zstd", "--cmdline=ZSTD nokaslr"]
        for mib, extra in [("64", []), ("1536", ["--profile16"])]:
            result = run(optional, fixture, flag + extra, mib)
            assert result.returncode == 3 and result.stdout == b"EZIBCD\0", result
            for label, blob in [(b"bzimage", fixture), (b"payload", payload), (b"elf", elf)]:
                assert label + b"-sha256=" + hashlib.sha256(blob).hexdigest().encode() in result.stderr
            assert b"entry=0000000001000090 loads=4" in result.stderr
            assert result.stderr.count(b"native-kernel-zstd load=") == 4

        # A boot record remains independent of native decompression. Inspect
        # its metadata from the ELF entry; never print the actual host seed.
        seeded_elf = bytearray(elf)
        code = bytes.fromhex("48 8b be 50 02 00 00 ba f8 03 00 00 "
                             "8b 47 08 ee 8b 47 0c ee f4")
        seeded_elf[2 * MIB + 0x90:2 * MIB + 0x90 + len(code)] = code
        seeded = bytearray(bz_fixture(compress(seeded_elf) +
                                      struct.pack("<I", len(seeded_elf))))
        struct.pack_into("<I", seeded, 0x268, 0x100)
        struct.pack_into("<4sIII", seeded, 2816, b"LToP", 16, 16, 0x80000009)
        for mib, extra in [("64", []), ("1536", ["--profile16"])]:
            result = run(optional, seeded, flag + extra + ["--rng-seed-host"], mib)
            assert result.returncode == 3 and result.stdout == b"\x09\x20", result
            assert b"rng-seed-host setup-type=9 bytes=32" in result.stderr
            assert b"guest-gpr" not in result.stderr and b" rcx=" not in result.stderr

        rejected = [(normal, fixture, flag),
                    (optional, fixture, flag + ["--native-kernel-zstd"]),
                    (optional, bytes(image()), flag)]
        for command in ["missing", "-- nokaslr", "nokaslr_extra", "test.nokaslr"]:
            rejected.append((optional, fixture,
                             ["--native-kernel-zstd", "--cmdline=" + command]))
        bad_payloads = [frame, frame + frame + struct.pack("<I", len(elf)),
                        frame[:-1] + struct.pack("<I", len(elf)),
                        frame + struct.pack("<I", 0),
                        frame + struct.pack("<I", len(elf) + 1),
                        frame + struct.pack("<I", 0xffffffff),
                        b"BAD!" + frame[4:] + struct.pack("<I", len(elf))]
        for bad in bad_payloads:
            rejected.append((optional, bz_fixture(bad), flag))
        for at, value in [(24, 0xffffffff81000090),
                          (64 + 3 * 56 + 24, 64 * MIB),
                          (64 + 56 + 24, BASE + 8)]:
            malformed = bytearray(elf)
            struct.pack_into("<Q", malformed, at, value)
            rejected.append((optional, bz_fixture(compress(malformed) +
                                                  struct.pack("<I", len(malformed))), flag))
        for executable, data, options in rejected:
            result = run(executable, data, options)
            assert result.returncode == 2 and not result.stdout, result
    print("Optional native Zstd/ELF CLI: exact entry, RSI, all loads, hashes, unchanged default and rejection PASS")


if __name__ == "__main__":
    main()
