#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate host packaging formats and refusals; never run ARM code or /init."""

import gzip
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zlib


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/linux"))
import make_ram_host_initramfs as BUILDER
from test_shell_initramfs import elf_fixture, parse_newc


def arm_fixture(extra=None):
    raw = elf_fixture(extra=extra)
    struct.pack_into("<H", raw, 18, 183)
    return bytes(raw)


def kernel_fixture():
    raw = bytearray(8192)
    raw[0x1fe:0x200] = b"\x55\xaa"
    raw[0x202:0x206] = b"HdrS"
    struct.pack_into("<H", raw, 0x206, 0x20f)
    struct.pack_into("<H", raw, 0x236, 1)
    return bytes(raw)


def guest_fixture(name="init"):
    # Structural fixture only. It is not a bootable guest or a CPU witness.
    archive = (BUILDER.newc_entry(name, 1, 0o100755, bytes(elf_fixture())) +
               BUILDER.newc_entry("TRAILER!!!", 0, 0))
    return gzip.compress(archive, mtime=0)


def inspect_uimage(data):
    if len(data) < 64:
        raise ValueError("short header")
    magic, hcrc, stamp, size, load, entry, dcrc, osid, arch, kind, comp, name = struct.unpack_from(">7I4B32s", data)
    if (magic, stamp, load, entry, osid, arch, kind, comp) != (0x27051956, 0, 0, 0, 5, 22, 3, 1):
        raise ValueError("wrong legacy RAMDISK contract")
    if size != len(data) - 64 or name.rstrip(b"\0") != b"Exoboot P0 RAM host":
        raise ValueError("wrong size or name")
    blank_crc = data[:4] + bytes(4) + data[8:64]
    if zlib.crc32(blank_crc) != hcrc or zlib.crc32(data[64:]) != dcrc:
        raise ValueError("CRC mismatch")
    return data[64:]


class RamHostInitramfs(unittest.TestCase):
    def inputs(self, root):
        paths = []
        for name, data in (("busybox", arm_fixture()), ("replay", arm_fixture()),
                           ("kernel", kernel_fixture()), ("guest", guest_fixture())):
            path = root / name
            path.write_bytes(data)
            paths.append(path)
        firmware = root / "firmware"
        firmware.mkdir()
        pins = {}
        for name in BUILDER.FIRMWARE:
            data = ("test-only firmware fixture: " + name).encode()
            (firmware / name).write_bytes(data)
            pins[name] = (len(data), hashlib.sha256(data).hexdigest())
        # Test fixture pins are in memory only. Production source pins are never
        # changed and have a separate real-pin refusal check below.
        return paths + [firmware], pins

    def test_archive_wrapper_payload_and_scope(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs, pins = self.inputs(root)
            with mock.patch.object(BUILDER, "FIRMWARE", pins):
                manifest = BUILDER.build(*inputs, root / "output")
            raw = (root / "output" / BUILDER.RAW_NAME).read_bytes()
            wrapped = (root / "output/initramfs").read_bytes()
            self.assertEqual(inspect_uimage(wrapped), raw)
            self.assertEqual(raw[:10], b"\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\xff")
            archive = gzip.decompress(raw)
            records = parse_newc(archive)
            files = {item["name"]: item for item in records}
            self.assertEqual(len(files), len(records))
            self.assertEqual(list(files), sorted(files))
            for name in ("init", "p0/usb-setup.sh", "p0/run-sample.sh", "p0/host-shell.sh"):
                self.assertEqual(files[name]["mode"], 0o100755)
                self.assertTrue(files[name]["data"].startswith(b"#!/p0/busybox sh\n"))
            for name in ("p0/busybox", "p0/ld16-fixed-replay"):
                self.assertEqual(files[name]["mode"], 0o100755)
                self.assertEqual(struct.unpack_from("<H", files[name]["data"], 18)[0], 183)
            self.assertEqual(files["guest/bzImage"]["data"], inputs[2].read_bytes())
            self.assertEqual(files["guest/initramfs.gz"]["data"], inputs[3].read_bytes())
            for name, device in (("dev/console", (5, 1)), ("dev/null", (1, 3)), ("dev/tty0", (4, 0))):
                self.assertTrue(stat.S_ISCHR(files[name]["mode"]))
                self.assertEqual(files[name]["rdev"], device)
            for name in BUILDER.APPLETS:
                self.assertEqual(files["p0/bin/" + name]["data"], b"../busybox")
                self.assertTrue(stat.S_ISLNK(files["p0/bin/" + name]["mode"]))
            for item in records:
                self.assertEqual((item["uid"], item["gid"], item["mtime"]), (0, 0, 0))
            for line in files["p0/inputs.sha256"]["data"].decode().splitlines():
                digest, name = line.split("  ")
                self.assertEqual(digest, hashlib.sha256(files[name[1:]]["data"]).hexdigest())
            for item in manifest["entries"]:
                self.assertEqual(item["sha256"], hashlib.sha256(files[item["name"]]["data"]).hexdigest())
            self.assertEqual(manifest["archive"]["sha256"], hashlib.sha256(archive).hexdigest())
            self.assertFalse(manifest["scope"]["physical_execution_verified"])
            self.assertFalse(manifest["scope"]["guest_shell_verified"])
            self.assertEqual(manifest["sample"]["automatic_runs"], 1)
            self.assertEqual(manifest["sample"]["disks"], [])
            self.assertEqual(json.loads((root / "output/manifest.json").read_text()), manifest)
            for index in (4, 24, 64, len(wrapped) - 1):
                broken = bytearray(wrapped)
                broken[index] ^= 1
                with self.subTest(corrupt_byte=index), self.assertRaises(ValueError):
                    inspect_uimage(broken)

    def test_reproducible_across_input_locations_modes_and_mtimes(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            outputs = []
            for index in range(2):
                source = root / f"input-{index}"
                source.mkdir()
                inputs, pins = self.inputs(source)
                for path in inputs[:4] + list(inputs[4].iterdir()):
                    path.chmod(0o600 if index else 0o755)
                    os.utime(path, (100 + index * 10000, 100 + index * 10000))
                target = root / f"result-{index}"
                with mock.patch.object(BUILDER, "FIRMWARE", pins):
                    BUILDER.build(*inputs, target)
                outputs.append({p.name: p.read_bytes() for p in target.iterdir()})
            self.assertEqual(outputs[0], outputs[1])

    def test_aarch64_reserved_elf_flags(self):
        self.assertEqual(BUILDER.validate_aarch64(arm_fixture())["machine_number"], 183)
        for flags in (1, 0x80000000, 0xffffffff):
            with self.subTest(flags=flags):
                obj = bytearray(arm_fixture())
                struct.pack_into("<I", obj, 48, flags)
                with self.assertRaisesRegex(ValueError, "ELF flags"):
                    BUILDER.validate_aarch64(obj)

    def test_static_architecture_and_dynamic_table_refusals(self):
        self.assertEqual(BUILDER.validate_aarch64(arm_fixture())["machine_number"], 183)
        cases = {"x86": bytes(elf_fixture()), "short": b"\x7fELF", "interpreter": arm_fixture((3, 4, 320, 0, 0, 16, 16, 1))}
        for name, offset, fmt, value in (("big-endian", 5, "B", 2), ("relocatable", 16, "H", 1),
                                        ("header-outside", 32, "Q", 480), ("entry-outside", 24, "Q", 0x600000),
                                        ("filesz-outside", 96, "Q", 513), ("mapped-extent", 104, "Q", BUILDER.MAX_ARCHIVE + 1)):
            data = bytearray(arm_fixture())
            struct.pack_into("<" + fmt, data, offset, value)
            cases[name] = data
        dynamic = bytearray(arm_fixture((2, 4, 320, 0x400140, 0x400140, 32, 32, 8)))
        struct.pack_into("<qQqQ", dynamic, 320, 7, 0, 0, 0)
        self.assertFalse(BUILDER.validate_aarch64(dynamic)["dt_needed"])
        needed = bytearray(dynamic)
        struct.pack_into("<q", needed, 320, 1)
        cases["needed"] = needed
        no_null = bytearray(dynamic)
        struct.pack_into("<q", no_null, 336, 7)
        cases["unterminated"] = no_null
        bad_mapping = bytearray(dynamic)
        struct.pack_into("<Q", bad_mapping, 136, 0x500140)
        cases["dynamic-mapping"] = bad_mapping
        for name, data in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                BUILDER.validate_aarch64(data)

    def test_kernel_and_guest_archive_refusals(self):
        self.assertEqual(BUILDER.validate_kernel(kernel_fixture())["xloadflags"], 1)
        for offset in (0x1fe, 0x202, 0x236):
            data = bytearray(kernel_fixture())
            data[offset] = 0
            with self.subTest(kernel_offset=offset), self.assertRaises(ValueError):
                BUILDER.validate_kernel(data)
        self.assertEqual(BUILDER.validate_guest_initramfs(guest_fixture())["entries"], 1)
        for data in (b"not gzip", guest_fixture()[:-5], guest_fixture("../init"),
                     guest_fixture("/init"), guest_fixture("other"), gzip.compress(b"not newc")):
            with self.subTest(guest_sha=hashlib.sha256(data).hexdigest()), self.assertRaises(ValueError):
                BUILDER.validate_guest_initramfs(data)
        with mock.patch.object(BUILDER, "MAX_ARCHIVE", 128), self.assertRaisesRegex(ValueError, "decompression"):
            BUILDER.validate_guest_initramfs(guest_fixture())

    def test_invalid_inputs_never_create_output_and_real_firmware_pins_refuse_fixture(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs, pins = self.inputs(root)
            target = root / "absent"
            with self.assertRaisesRegex(ValueError, "firmware"):
                BUILDER.build(*inputs, target)
            self.assertFalse(target.exists())
            for index in range(4):
                original = inputs[index].read_bytes()
                inputs[index].write_bytes(b"invalid")
                with mock.patch.object(BUILDER, "FIRMWARE", pins), self.assertRaises(ValueError):
                    BUILDER.build(*inputs, target)
                self.assertFalse(target.exists())
                inputs[index].write_bytes(original)
            with mock.patch.object(BUILDER, "FIRMWARE", pins), self.assertRaises(ValueError):
                BUILDER.build(root, *inputs[1:], target)
            self.assertFalse(target.exists())

    def test_existing_paths_are_not_replaced(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            inputs, pins = self.inputs(root)
            existing = root / "existing"
            existing.mkdir()
            (existing / "keep").write_bytes(b"keep")
            with mock.patch.object(BUILDER, "FIRMWARE", pins):
                for output in (existing, inputs[0]):
                    with self.subTest(output=output), self.assertRaises(FileExistsError):
                        BUILDER.build(*inputs, output)
                link = root / "dangling"
                try:
                    link.symlink_to(root / "missing")
                except OSError:
                    pass
                else:
                    with self.assertRaises(FileExistsError):
                        BUILDER.build(*inputs, link)
                    self.assertTrue(link.is_symlink())
                    self.assertFalse((root / "missing").exists())
            self.assertEqual((existing / "keep").read_bytes(), b"keep")
            self.assertEqual(inputs[0].read_bytes(), arm_fixture())

    @unittest.skipUnless(shutil.which("sh"), "POSIX shell syntax checker unavailable")
    def test_host_scripts_have_valid_syntax_without_execution(self):
        for name in BUILDER.SCRIPTS:
            script = BUILDER.HERE / "ram_host" / name
            with self.subTest(script=name):
                run = subprocess.run([shutil.which("sh"), "-n", str(script)], capture_output=True, timeout=5)
                self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
