#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Inspect generated archives and malformed ELF refusals, without executing a guest."""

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


SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_shell_initramfs.py"
SPEC = importlib.util.spec_from_file_location("shell_initramfs", SCRIPT)
BUILDER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILDER)


def elf_fixture(kind=2, extra=None):
    """A structural ELF fixture, deliberately not a BusyBox or boot witness."""
    data = bytearray(512)
    base = 0x400000 if kind == 2 else 0
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    struct.pack_into("<16sHHIQQQIHHHHHH", data, 0, ident, kind, 62, 1,
                     base + 0x100, 64, 0, 0, 64, 56, 1 + (extra is not None), 0, 0, 0)
    struct.pack_into("<IIQQQQQQ", data, 64, 1, 5, 0, base, base, len(data), len(data), 4096)
    if extra is not None:
        struct.pack_into("<IIQQQQQQ", data, 120, *extra)
    data[256:265] = bytes.fromhex("b8 3c 00 00 00 31 ff 0f 05")
    return data


def parse_newc(data):
    """Independent reader, including all metadata and alignment checks."""
    offset = 0
    result = []
    while True:
        if data[offset:offset + 6] != b"070701":
            raise AssertionError("bad newc magic")
        values = [int(data[offset + 6 + 8 * i:offset + 14 + 8 * i], 16) for i in range(13)]
        inode, mode, uid, gid, nlink, mtime, size, devmaj, devmin, rmaj, rmin, namesize, crc = values
        start = offset + 110
        name = data[start:start + namesize]
        if not name or name[-1] != 0 or b"\0" in name[:-1]:
            raise AssertionError("bad newc name")
        payload_start = (start + namesize + 3) & ~3
        payload_end = payload_start + size
        next_entry = (payload_end + 3) & ~3
        if any(data[start + namesize:payload_start]) or any(data[payload_end:next_entry]):
            raise AssertionError("nonzero padding")
        if payload_end > len(data):
            raise AssertionError("truncated entry")
        decoded = name[:-1].decode("ascii")
        if decoded == "TRAILER!!!":
            if any(data[next_entry:]):
                raise AssertionError("trailing nonzero data")
            return result
        result.append({"name": decoded, "inode": inode, "mode": mode, "uid": uid, "gid": gid,
                       "nlink": nlink, "mtime": mtime, "dev": (devmaj, devmin),
                       "rdev": (rmaj, rmin), "crc": crc, "data": data[payload_start:payload_end]})
        offset = next_entry


class ShellInitramfs(unittest.TestCase):
    def test_archive_has_real_payload_console_tty_and_applet_links(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            supplied = root / "supplied"
            raw = elf_fixture()
            supplied.write_bytes(raw)
            manifest = BUILDER.build(supplied, root / "image")
            image = (root / "image" / BUILDER.IMAGE_NAME).read_bytes()
            self.assertEqual(image[:10], b"\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\xff")
            archive = gzip.decompress(image)
            parsed = parse_newc(archive)
            paths = [entry["name"] for entry in parsed]
            self.assertEqual(paths, sorted(paths))
            self.assertEqual(len(paths), len(set(paths)))
            files = {entry["name"]: entry for entry in parsed}
            self.assertEqual(files["bin/busybox"]["data"], raw)
            self.assertEqual(files["bin/busybox"]["mode"], 0o100755)
            self.assertEqual(files["init"]["mode"], 0o100755)
            self.assertTrue(files["init"]["data"].startswith(b"#!/bin/sh\n"))
            for name in ("bin", "dev", "proc", "sys", "root", "tmp"):
                self.assertTrue(stat.S_ISDIR(files[name]["mode"]))
            for name, numbers in {"console": (5, 1), "null": (1, 3),
                                  "tty": (5, 0), "ttyS0": (4, 64)}.items():
                self.assertTrue(stat.S_ISCHR(files["dev/" + name]["mode"]))
                self.assertEqual(files["dev/" + name]["rdev"], numbers)
            for name in ("sh", "mount", "setsid", "cttyhack", "sleep", "cat", "uname"):
                link = files["bin/" + name]
                self.assertTrue(stat.S_ISLNK(link["mode"]))
                self.assertEqual(link["data"], b"busybox")
            for entry in parsed:
                self.assertEqual((entry["uid"], entry["gid"], entry["mtime"], entry["crc"]), (0, 0, 0, 0))
                self.assertEqual(entry["dev"], (0, 0))
            self.assertEqual([entry["inode"] for entry in parsed], list(range(1, len(parsed) + 1)))
            self.assertEqual(manifest["busybox"]["sha256"], hashlib.sha256(raw).hexdigest())
            self.assertEqual(manifest["archive"]["sha256"], hashlib.sha256(archive).hexdigest())
            self.assertEqual(manifest["output"]["sha256"], hashlib.sha256(image).hexdigest())
            self.assertEqual(manifest["output"]["bytes"], len(image))
            self.assertFalse(manifest["busybox"]["applets_verified"])
            self.assertFalse(manifest["compatibility"]["cpu_compatibility_verified"])
            self.assertFalse(manifest["compatibility"]["physical_execution_verified"])
            self.assertEqual(json.loads((root / "image/manifest.json").read_text()), manifest)
            for record in manifest["entries"]:
                self.assertEqual(record["sha256"], hashlib.sha256(files[record["name"]]["data"]).hexdigest())

    def test_cli_is_reproducible_across_input_names_modes_and_mtimes(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            images = []
            for index in range(2):
                supplied = root / f"different name {index}"
                supplied.write_bytes(elf_fixture())
                supplied.chmod(0o600 if index else 0o755)
                os.utime(supplied, (100 + index * 10000, 100 + index * 10000))
                output = root / f"result {index}"
                run = subprocess.run([sys.executable, "-B", str(SCRIPT), "--busybox", str(supplied), str(output)],
                                     capture_output=True, text=True, timeout=15)
                self.assertEqual(run.returncode, 0, run.stderr)
                self.assertIn("unverified", run.stdout)
                images.append(((output / BUILDER.IMAGE_NAME).read_bytes(), (output / "manifest.json").read_bytes()))
            self.assertEqual(images[0], images[1])

    def test_static_pie_without_needed_is_accepted(self):
        data = elf_fixture(3, (2, 4, 320, 320, 320, 32, 32, 8))
        struct.pack_into("<qQqQ", data, 320, 7, 0, 0, 0)  # DT_RELA, DT_NULL
        self.assertEqual(BUILDER.validate_busybox(data)["type"], "ET_DYN")

    def test_refuses_wrong_architecture_and_malformed_load_images(self):
        cases = {"short": b"\x7fELF", "not-elf": bytes(512),
                 "too-large": bytes(BUILDER.MAX_BUSYBOX_BYTES + 1)}
        for name, offset, fmt, value in (
            ("ELF32", 4, "B", 1), ("big-endian", 5, "B", 2),
            ("aarch64", 18, "H", 183), ("relocatable", 16, "H", 1),
            ("version", 20, "I", 2), ("ehsize", 52, "H", 32),
            ("no-headers", 56, "H", 0), ("too-many-headers", 56, "H", 129),
            ("short-phdr", 54, "H", 55), ("outside-phdr", 32, "Q", 480),
            ("no-load", 64, "I", 4), ("no-execute", 68, "I", 4),
            ("outside-entry", 24, "Q", 0x500000), ("bss-entry", 24, "Q", 0x400200),
            ("outside-file", 96, "Q", 513), ("filesz-over-memsz", 104, "Q", 256),
            ("huge-memory", 104, "Q", BUILDER.MAX_LOAD_BYTES + 1),
            ("noncanonical-load", 80, "Q", 1 << 47), ("bad-alignment", 112, "Q", 3),
        ):
            data = elf_fixture()
            struct.pack_into("<" + fmt, data, offset, value)
            cases[name] = data
        for name, data in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                BUILDER.validate_busybox(data)
        excessive_alignment = elf_fixture(3)
        struct.pack_into("<Q", excessive_alignment, 112, 1 << 63)
        with self.assertRaisesRegex(ValueError, "alignment"):
            BUILDER.validate_busybox(excessive_alignment)

    def test_refuses_dynamic_loader_dependencies_and_bad_dynamic_tables(self):
        cases = {"interpreter": elf_fixture(extra=(3, 4, 320, 0, 0, 16, 16, 1))}
        needed = elf_fixture(3, (2, 4, 320, 320, 320, 32, 32, 8))
        struct.pack_into("<qQqQ", needed, 320, 1, 0, 0, 0)
        cases["needed"] = needed
        no_null = elf_fixture(3, (2, 4, 320, 320, 320, 16, 16, 8))
        struct.pack_into("<qQ", no_null, 320, 7, 0)
        cases["unterminated"] = no_null
        for name, size, offset in (("odd-size", 17, 320), ("empty", 0, 320),
                                   ("outside", 32, 500), ("excessive", 65552, 320)):
            cases[name] = elf_fixture(3, (2, 4, offset, offset, offset, size, size, 8))
        cases["wrong-mapped-address"] = elf_fixture(3, (2, 4, 320, 400, 400, 16, 16, 8))
        cases["short-dynamic-memory"] = elf_fixture(3, (2, 4, 320, 320, 320, 32, 16, 8))
        repeated = elf_fixture(3, (2, 4, 320, 320, 320, 16, 16, 8))
        struct.pack_into("<H", repeated, 56, 3)
        struct.pack_into("<IIQQQQQQ", repeated, 176, 2, 4, 352, 352, 352, 16, 16, 8)
        cases["repeated-dynamic"] = repeated
        for name, data in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                BUILDER.validate_busybox(data)

    def test_invalid_inputs_create_no_output_and_existing_outputs_are_preserved(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            supplied = root / "input"
            supplied.write_bytes(b"not an ELF")
            with self.assertRaises(ValueError):
                BUILDER.build(supplied, root / "absent")
            self.assertFalse((root / "absent").exists())
            with self.assertRaises(ValueError):
                BUILDER.build(root, root / "absent")
            supplied.write_bytes(elf_fixture())
            original = supplied.read_bytes()
            existing = root / "existing"
            existing.mkdir()
            (existing / "sentinel").write_bytes(b"keep")
            for output in (existing, supplied):
                with self.subTest(output=output), self.assertRaises(FileExistsError):
                    BUILDER.build(supplied, output)
            self.assertEqual(supplied.read_bytes(), original)
            self.assertEqual(list(existing.iterdir()), [existing / "sentinel"])
            self.assertEqual((existing / "sentinel").read_bytes(), b"keep")
            if hasattr(os, "symlink"):
                link = root / "dangling"
                try:
                    link.symlink_to(root / "missing")
                except OSError:
                    return  # Windows accounts may lack symlink permission.
                with self.assertRaises(FileExistsError):
                    BUILDER.build(supplied, link)
                self.assertTrue(link.is_symlink())
                self.assertFalse((root / "missing").exists())

    @unittest.skipUnless(shutil.which("sh"), "POSIX shell syntax checker unavailable")
    def test_init_has_valid_shell_syntax(self):
        run = subprocess.run([shutil.which("sh"), "-n"], input=BUILDER.INIT,
                             capture_output=True, timeout=5)
        self.assertEqual(run.returncode, 0, run.stderr)


    @unittest.skipUnless(hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"), "POSIX FIFO required")
    def test_refuses_fifo_replacement_between_stat_and_open(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            supplied = root / "input"
            supplied.write_bytes(elf_fixture())
            output = root / "out"
            script = """
import runpy, sys, os
from pathlib import Path
builder = runpy.run_path(sys.argv[1])
source, output = map(Path, sys.argv[2:])
original = Path.stat
def swap(self, *args, **kwargs):
    result = original(self, *args, **kwargs)
    if self == source:
        self.unlink()
        os.mkfifo(self)
    return result
Path.stat = swap
try:
    builder['build'](source, output)
except ValueError:
    sys.exit(0)
sys.exit(1)
"""
            run = subprocess.run([sys.executable, "-B", "-c", script, str(SCRIPT),
                                  str(supplied), str(output)], capture_output=True, timeout=3)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertTrue(stat.S_ISFIFO(supplied.lstat().st_mode))
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
