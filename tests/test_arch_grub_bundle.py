# SPDX-License-Identifier: GPL-3.0-or-later
"""Host-only validation of inputs to the Arch guest boot bundle."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import os
from types import SimpleNamespace

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_arch_grub_bundle.py"
SPEC = importlib.util.spec_from_file_location("arch_grub_bundle", SCRIPT)
BUILDER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILDER)


def efi_fixture(machine=0x8664, magic=0x20b, subsystem=10):
    image = bytearray(0x200)
    image[:2] = b"MZ"
    image[0x3c:0x40] = (0x80).to_bytes(4, "little")
    image[0x80:0x84] = b"PE\0\0"
    image[0x84:0x86] = machine.to_bytes(2, "little")
    image[0x86:0x88] = (1).to_bytes(2, "little")
    image[0x94:0x96] = (0xf0).to_bytes(2, "little")
    image[0x96:0x98] = (0x202).to_bytes(2, "little")
    image[0x98:0x9a] = magic.to_bytes(2, "little")
    image[0xdc:0xde] = subsystem.to_bytes(2, "little")
    image[0xd0:0xd4] = (0x2000).to_bytes(4, "little")
    image[0xd4:0xd8] = (0x1c0).to_bytes(4, "little")
    image[0xa8:0xac] = (0x1000).to_bytes(4, "little")
    image[0x190:0x194] = (0x40).to_bytes(4, "little")
    image[0x194:0x198] = (0x1000).to_bytes(4, "little")
    image[0x1ac:0x1b0] = (0x60000020).to_bytes(4, "little")
    image[0x188:0x190] = b".text\0\0\0"
    image[0x198:0x19c] = (0x40).to_bytes(4, "little")
    image[0x19c:0x1a0] = (0x1c0).to_bytes(4, "little")
    return image


class KernelInputTests(unittest.TestCase):
    def test_efi_coff_header_requires_executable_image_flag(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            for flags in (0, 0x200, 0x2000, 0xffff & ~2):
                with self.subTest(flags=flags):
                    image = efi_fixture()
                    image[0x96:0x98] = flags.to_bytes(2, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)
            for flags in (2, 0x20e):
                image = efi_fixture()
                image[0x96:0x98] = flags.to_bytes(2, "little")
                path.write_bytes(image)
                BUILDER.require_x64_efi_application(path)

    def test_efi_entrypoint_requires_executable_file_backed_section(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            for name, offset, value in (
                    ("zero_entry", 0xa8, 0),
                    ("outside_section", 0xa8, 0x1040),
                    ("not_executable", 0x1ac, 0x40000020),
                    ("zero_raw_data", 0x198, 0),
                    ("virtual_padding", 0x190, 0x10)):
                with self.subTest(name=name):
                    image = efi_fixture()
                    if name == "virtual_padding":
                        image[0xa8:0xac] = (0x1010).to_bytes(4, "little")
                    image[offset:offset+4] = value.to_bytes(4, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)
            image = efi_fixture()
            image[0xa8:0xac] = (0x103f).to_bytes(4, "little")
            path.write_bytes(image)
            BUILDER.require_x64_efi_application(path)

    def test_efi_section_table_and_raw_data_must_fit_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            path.write_bytes(efi_fixture())
            BUILDER.require_x64_efi_application(path)
            for name, offset, value, width in (
                    ("no_sections", 0x86, 0, 2),
                    ("truncated_table", 0x86, 4, 2),
                    ("section_past_eof", 0x198, 0x41, 4),
                    ("section_overlaps_headers", 0x19c, 0x80, 4)):
                with self.subTest(name=name):
                    image = efi_fixture()
                    image[offset:offset+width] = value.to_bytes(width, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)

    def test_efi_section_raw_ranges_do_not_overlap(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            image = efi_fixture()
            image.extend(bytes(0x100))
            image[0x86:0x88] = (2).to_bytes(2, "little")
            image[0x19c:0x1a0] = (0x200).to_bytes(4, "little")
            image[0xd4:0xd8] = (0x200).to_bytes(4, "little")
            second = 0x1b0
            image[second:second+8] = b".data\0\0\0"
            image[second+8:second+12] = (0x40).to_bytes(4, "little")
            image[second+12:second+16] = (0x1040).to_bytes(4, "little")
            image[second+16:second+20] = (0x40).to_bytes(4, "little")
            image[second+20:second+24] = (0x240).to_bytes(4, "little")
            path.write_bytes(image)
            BUILDER.require_x64_efi_application(path)
            for offset in (0x200, 0x220):
                with self.subTest(offset=offset):
                    image[second+20:second+24] = offset.to_bytes(4, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)

    def test_efi_virtual_ranges_must_fit_image_and_not_overlap(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            image = efi_fixture()
            image.extend(bytes(0x100))
            image[0x86:0x88] = (2).to_bytes(2, "little")
            image[0x19c:0x1a0] = (0x200).to_bytes(4, "little")
            image[0xd4:0xd8] = (0x200).to_bytes(4, "little")
            second = 0x1b0
            image[second:second+8] = b".data\0\0\0"
            image[second+8:second+12] = (0x40).to_bytes(4, "little")
            image[second+16:second+20] = (0x40).to_bytes(4, "little")
            image[second+20:second+24] = (0x240).to_bytes(4, "little")
            for address in (0x1040, 0x1fc0):
                image[second+12:second+16] = address.to_bytes(4, "little")
                path.write_bytes(image)
                BUILDER.require_x64_efi_application(path)
            for name, address in (("overlap", 0x1020), ("same_start", 0x1000),
                                  ("past_image", 0x1ff0), ("zero_rva", 0),
                                  ("wraparound", 0xfffffff0)):
                with self.subTest(name=name):
                    image[second+12:second+16] = address.to_bytes(4, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)

    def test_efi_headers_must_cover_table_and_not_overlap_sections(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            for name, headers, rva in (
                    ("zero_headers", 0, 0x1000),
                    ("short_headers", 0x190, 0x1000),
                    ("past_file", 0x201, 0x1000),
                    ("raw_overlap", 0x1e0, 0x1000),
                    ("virtual_overlap", 0x1c0, 0x100)):
                with self.subTest(name=name):
                    image = efi_fixture()
                    image[0xd4:0xd8] = headers.to_bytes(4, "little")
                    image[0x194:0x198] = rva.to_bytes(4, "little")
                    image[0xa8:0xac] = rva.to_bytes(4, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)
            path.write_bytes(efi_fixture())
            BUILDER.require_x64_efi_application(path)

    def test_efi_directory_count_must_fit_optional_header(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            for count in (0, 16, 17, 0xffffffff):
                with self.subTest(count=count):
                    image = efi_fixture()
                    image[0x104:0x108] = count.to_bytes(4, "little")
                    path.write_bytes(image)
                    if count <= 16:
                        BUILDER.require_x64_efi_application(path)
                    else:
                        with self.assertRaisesRegex(ValueError, "GRUB output"):
                            BUILDER.require_x64_efi_application(path)

    def test_efi_directory_ranges_must_fit_image_or_certificate_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            for index, address, length, valid in (
                    (5, 0x1000, 0x40, True),
                    (5, 0x1ff0, 0x10, True),
                    (5, 0x1ff0, 0x11, False),
                    (5, 0xfffffff0, 0x40, False),
                    (4, 0x1f0, 0x10, True),
                    (4, 0x1f0, 0x11, False),
                    (4, 0x1000, 0x10, False)):
                with self.subTest(index=index, address=address, length=length):
                    image = efi_fixture()
                    image[0x104:0x108] = (16).to_bytes(4, "little")
                    start = 0x108 + index * 8
                    image[start:start+4] = address.to_bytes(4, "little")
                    image[start+4:start+8] = length.to_bytes(4, "little")
                    path.write_bytes(image)
                    if valid:
                        BUILDER.require_x64_efi_application(path)
                    else:
                        with self.assertRaisesRegex(ValueError, "GRUB output"):
                            BUILDER.require_x64_efi_application(path)

    def test_nonempty_efi_directory_requires_nonzero_address(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "boot.efi"
            for index in (4, 5):
                with self.subTest(index=index):
                    image = efi_fixture()
                    image[0x104:0x108] = (16).to_bytes(4, "little")
                    start = 0x108 + index * 8
                    image[start+4:start+8] = (8).to_bytes(4, "little")
                    path.write_bytes(image)
                    with self.assertRaisesRegex(ValueError, "GRUB output"):
                        BUILDER.require_x64_efi_application(path)
            path.write_bytes(efi_fixture())
            BUILDER.require_x64_efi_application(path)

    def test_nonregular_input_rejected_before_open(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            paths = [root, root / "missing"]
            if hasattr(os, "mkfifo"):
                fifo = root / "kernel.fifo"
                os.mkfifo(fifo)
                paths.append(fifo)
            for path in paths:
                with self.subTest(path=path), patch.object(
                        Path, "open", side_effect=AssertionError("unexpected open")):
                    with self.assertRaisesRegex(ValueError, "regular file"):
                        BUILDER.require_x64_bzimage(path)

    def test_regular_header_and_invalid_header(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "kernel"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            path.write_bytes(header)
            BUILDER.require_x64_bzimage(path)
            header[0x236] = 0
            path.write_bytes(header)
            with self.assertRaisesRegex(ValueError, "bzImage"):
                BUILDER.require_x64_bzimage(path)


    def test_staged_inputs_checked_before_grub(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            output = root / "output"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs, output=output,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            real_copy = BUILDER.shutil.copyfile
            for kind in ("kernel", "initramfs"):
                with self.subTest(kind=kind):
                    args.output = root / ("rejected-" + kind)
                    kernel.write_bytes(header)
                    initramfs.write_bytes(b"fixture")
                    def copy(source, destination):
                        if kind == "kernel" and source == kernel:
                            kernel.write_bytes(b"invalid kernel")
                        if kind == "initramfs" and source == initramfs:
                            initramfs.write_bytes(b"")
                        return real_copy(source, destination)
                    with patch.object(BUILDER.shutil, "copyfile", side_effect=copy), patch.object(
                            BUILDER.subprocess, "run") as run:
                        with self.assertRaisesRegex(ValueError, "bzImage|nonempty"):
                            BUILDER.build(args)
                        run.assert_not_called()
                    self.assertFalse(args.output.exists())
                    self.assertFalse(list(root.glob(".skrillex-grub-*")))
            args.output = output
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            def build_boot(command, **kwargs):
                for item in command:
                    if item.startswith("--output="):
                        Path(item.split("=", 1)[1]).write_bytes(efi_fixture())
            with patch.object(BUILDER.subprocess, "run", side_effect=build_boot) as run:
                BUILDER.build(args)
                self.assertEqual(run.call_count, 2)
            self.assertEqual((output / "vmlinuz-linux").read_bytes(), header)
            self.assertEqual((output / "initramfs-linux.img").read_bytes(), b"fixture")
            self.assertTrue((output / "SHA256SUMS").is_file())

    def test_grub_must_not_change_staged_payload(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            for name in ("vmlinuz-linux", "initramfs-linux.img", "skrillex-grub.cfg", "skrillex-arch.tag", "unexpected"):
                with self.subTest(name=name):
                    args.output = root / ("rejected-" + name)
                    def build_boot(command, **kwargs):
                        for item in command:
                            if item.startswith("--output="):
                                boot = Path(item.split("=", 1)[1])
                                boot.write_bytes(efi_fixture())
                                payload = boot.parents[2] / name
                                payload.write_bytes((payload.read_bytes() if payload.exists() else b"") + b"x")
                    with patch.object(BUILDER.subprocess, "run", side_effect=build_boot):
                        with self.assertRaisesRegex(ValueError, "staged payload changed|unexpected staged bundle"):
                            BUILDER.build(args)
                    self.assertFalse(args.output.exists())

    def test_script_check_must_not_change_payload_before_grub_build(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            for name in ("skrillex-grub.cfg", "vmlinuz-linux", "initramfs-linux.img", "skrillex-arch.tag"):
                with self.subTest(name=name):
                    args.output = root / ("rejected-" + name)
                    saved = {}
                    def command_runner(command, **kwargs):
                        if command[0] == "check":
                            path = Path(command[1]).parent / name
                            saved[path] = path.read_bytes()
                            path.write_bytes(saved[path] + b"x")
                        else:
                            # Restoring after embedding would evade a final-only check.
                            boot = Path(next(item.split("=", 1)[1] for item in command
                                             if item.startswith("--output=")))
                            boot.write_bytes(efi_fixture())
                            for path, content in saved.items():
                                path.write_bytes(content)
                    with patch.object(BUILDER.subprocess, "run", side_effect=command_runner) as run:
                        with self.assertRaisesRegex(ValueError, "staged payload changed"):
                            BUILDER.build(args)
                        self.assertEqual(run.call_count, 1)
                    self.assertFalse(args.output.exists())

    def test_valid_looking_input_substitution_during_copy_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            real_copy = BUILDER.shutil.copyfile
            for target in (kernel, initramfs):
                with self.subTest(target=target.name):
                    kernel.write_bytes(header + b"original")
                    initramfs.write_bytes(b"original")
                    args.output = root / ("rejected-" + target.name)
                    def copy(source, destination):
                        original = source.read_bytes()
                        if source == target:
                            source.write_bytes(original[:-1] + b"X")
                        try:
                            return real_copy(source, destination)
                        finally:
                            if source == target:
                                source.write_bytes(original)
                    def runner(command, **kwargs):
                        for item in command:
                            if item.startswith("--output="):
                                Path(item.split("=", 1)[1]).write_bytes(efi_fixture())
                    with patch.object(BUILDER.shutil, "copyfile", side_effect=copy), patch.object(
                            BUILDER.subprocess, "run", side_effect=runner) as run:
                        with self.assertRaisesRegex(ValueError, "staged input differs"):
                            BUILDER.build(args)
                        run.assert_not_called()
                    self.assertFalse(args.output.exists())
                    self.assertFalse(list(root.glob(".skrillex-grub-*")))

    def test_checker_cannot_prepopulate_grub_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            for relative in ("EFI/BOOT/BOOTX64.EFI", "unexpected"):
                with self.subTest(relative=relative):
                    args.output = root / ("rejected-" + Path(relative).name)
                    def runner(command, **kwargs):
                        if command[0] == "check":
                            (Path(command[1]).parent / relative).write_bytes(efi_fixture())
                        # Build returns success without writing a boot file.
                    with patch.object(BUILDER.subprocess, "run", side_effect=runner) as run:
                        with self.assertRaisesRegex(ValueError, "unexpected staged bundle"):
                            BUILDER.build(args)
                        self.assertEqual(run.call_count, 1)
                    self.assertFalse(args.output.exists())
                    self.assertFalse(list(root.glob(".skrillex-grub-*")))

    def test_successful_grub_command_must_produce_nonempty_regular_boot_file(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            for kind in ("missing", "empty", "directory", "symlink", "garbage", "wrong_machine", "wrong_magic", "wrong_subsystem", "truncated"):
                with self.subTest(kind=kind):
                    args.output = root / ("rejected-" + kind)
                    def build_boot(command, **kwargs):
                        for item in command:
                            if item.startswith("--output="):
                                boot = Path(item.split("=", 1)[1])
                                if kind == "empty":
                                    boot.touch()
                                elif kind == "directory":
                                    boot.mkdir()
                                elif kind == "symlink":
                                    try:
                                        boot.symlink_to(kernel)
                                    except OSError as error:
                                        self.skipTest(f"Symlinks not available: {error}")
                                elif kind == "garbage":
                                    boot.write_bytes(b"not PE")
                                elif kind == "wrong_machine":
                                    boot.write_bytes(efi_fixture(machine=0xaa64))
                                elif kind == "wrong_magic":
                                    boot.write_bytes(efi_fixture(magic=0x10b))
                                elif kind == "wrong_subsystem":
                                    boot.write_bytes(efi_fixture(subsystem=3))
                                elif kind == "truncated":
                                    boot.write_bytes(efi_fixture()[:0xa0])
                    with patch.object(BUILDER.subprocess, "run", side_effect=build_boot):
                        with self.assertRaisesRegex(ValueError, "GRUB output"):
                            BUILDER.build(args)
                    self.assertFalse(args.output.exists())
                    self.assertFalse(list(root.glob(".skrillex-grub-*")))



    def test_output_created_during_build_is_not_overwritten(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None,
                                   output=root / "other-owner")
            def runner(command, **kwargs):
                for item in command:
                    if item.startswith("--output="):
                        Path(item.split("=", 1)[1]).write_bytes(efi_fixture())
                        args.output.mkdir()
            with patch.object(BUILDER.subprocess, "run", side_effect=runner):
                with self.assertRaisesRegex(FileExistsError, "refusing to overwrite"):
                    BUILDER.build(args)
            self.assertTrue(args.output.is_dir())
            self.assertFalse(list(args.output.iterdir()))
            self.assertFalse(list(root.glob(".skrillex-grub-*")))

    def test_boot_bytes_changed_after_validation_are_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None,
                                   output=root / "rejected")
            def runner(command, **kwargs):
                for item in command:
                    if item.startswith("--output="):
                        Path(item.split("=", 1)[1]).write_bytes(efi_fixture())
            original = BUILDER.require_x64_efi_application
            def validate(path):
                original(path)
                path.write_bytes(b"changed after PE validation")
            with patch.object(BUILDER.subprocess, "run", side_effect=runner), patch.object(
                    BUILDER, "require_x64_efi_application", side_effect=validate):
                with self.assertRaisesRegex(ValueError, "staged payload changed"):
                    BUILDER.build(args)
            self.assertFalse(args.output.exists())
            self.assertFalse(list(root.glob(".skrillex-grub-*")))

    def test_final_checksum_write_cannot_publish_changed_bundle(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            def runner(command, **kwargs):
                for item in command:
                    if item.startswith("--output="):
                        Path(item.split("=", 1)[1]).write_bytes(efi_fixture())
            original = Path.write_text
            for name in ("vmlinuz-linux", "EFI/BOOT/BOOTX64.EFI", "SHA256SUMS", "extra"):
                with self.subTest(name=name):
                    args.output = root / ("rejected-" + name.replace("/", "-"))
                    def write_text(path, *a, **kw):
                        result = original(path, *a, **kw)
                        if path.name == "SHA256SUMS":
                            (path.parent / name).write_bytes(b"changed")
                        return result
                    with patch.object(BUILDER.subprocess, "run", side_effect=runner), patch.object(
                            Path, "write_text", write_text):
                        with self.assertRaisesRegex(ValueError, "staged payload changed|unexpected staged bundle"):
                            BUILDER.build(args)
                    self.assertFalse(args.output.exists())
                    self.assertFalse(list(root.glob(".skrillex-grub-*")))

    def test_generated_payload_cannot_change_during_input_copy(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            kernel, initramfs = root / "kernel", root / "initramfs"
            header = bytearray(0x238)
            header[0x1fe:0x200] = bytes.fromhex("55aa")
            header[0x202:0x206] = b"HdrS"
            header[0x206:0x208] = bytes.fromhex("0c02")
            header[0x211] = header[0x236] = 1
            kernel.write_bytes(header)
            initramfs.write_bytes(b"fixture")
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="build", grub_directory=None)
            real_copy = BUILDER.shutil.copyfile
            for name in ("skrillex-grub.cfg", "skrillex-arch.tag"):
                with self.subTest(name=name):
                    args.output = root / ("rejected-" + name)
                    def copy(source, destination):
                        result = real_copy(source, destination)
                        if source == kernel:
                            target = destination.parent / name
                            target.write_bytes(target.read_bytes() + b"\n# changed\n")
                        return result
                    def runner(command, **kwargs):
                        for item in command:
                            if item.startswith("--output="):
                                Path(item.split("=", 1)[1]).write_bytes(efi_fixture())
                    with patch.object(BUILDER.shutil, "copyfile", side_effect=copy), patch.object(
                            BUILDER.subprocess, "run", side_effect=runner) as run:
                        with self.assertRaisesRegex(ValueError, "staged payload changed"):
                            BUILDER.build(args)
                        run.assert_not_called()
                    self.assertFalse(args.output.exists())
                    self.assertFalse(list(root.glob(".skrillex-grub-*")))


if __name__ == "__main__":
    unittest.main()
