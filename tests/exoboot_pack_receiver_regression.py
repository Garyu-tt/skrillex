#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-only integration of the Python packer and C V1 receiver.

The slot patch below is a synthetic byte-interface fixture, not Exoboot
firmware, BPMP execution, or an ARM64 boot test. Requires a POSIX C compiler.
"""
import ctypes
import importlib.util
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("packer", ROOT / "tools/exoboot/pack_launcher.py")
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)


def main():
    with tempfile.TemporaryDirectory(prefix="skr-handoff-contract-") as tmp:
        lib = Path(tmp) / "handoff.so"
        subprocess.run([
            "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic",
            "-shared", "-fPIC", "-I" + str(ROOT / "include"),
            str(ROOT / "source/exoboot_handoff.c"), "-o", str(lib),
        ], check=True, timeout=60)
        receiver = ctypes.CDLL(str(lib)).skr_exoboot_machine_path
        receiver.argtypes = [ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t,
                             ctypes.POINTER(ctypes.c_char)]
        receiver.restype = ctypes.c_int

        def check(slot, expected=None):
            source = (ctypes.c_uint8 * len(slot)).from_buffer_copy(slot)
            out = ctypes.create_string_buffer(b"\xa5" * 128, 128)
            result = receiver(source, len(slot), out)
            assert bytes(source) == slot, "receiver mutated its input"
            if expected is None:
                assert result == 0 and out.raw == b"\xa5" * 128
            else:
                assert result == 1 and out.raw[:len(expected) + 1] == expected + b"\0"

        count = 0
        for residue in range(16):
            raw = bytes(range(1, 1 + 32 + residue))
            packed = packer.pack(raw)
            offset = len(packed) - 144
            assert offset % 16 == 0
            assert packed[:offset] == raw + bytes(offset - len(raw))
            blank = packed[offset:]
            check(blank)
            count += 1
            for stem in (b"a", b"A_9-" * 15):
                name = b"skrillex/machines/" + stem + b".ini"
                # Patch only the final V1 slot as specified by the byte ABI.
                image = bytearray(packed)
                image[offset + 12:offset + 16] = len(name).to_bytes(4, "little")
                image[offset + 16:offset + 16 + len(name)] = name
                assert image[:offset] == packed[:offset]
                slot = bytes(image[offset:])
                check(slot, name)
                check(bytes(image))  # whole payload is not a V1 slot
                for index in (0, 8, 13, 16, 16 + len(name)):
                    bad = bytearray(slot)
                    bad[index] ^= 0x80
                    check(bytes(bad))
                count += 7
        print(f"Exoboot pack/receiver byte contract: {count} checks PASS")


if __name__ == "__main__":
    main()
