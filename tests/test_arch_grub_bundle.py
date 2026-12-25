# SPDX-License-Identifier: GPL-3.0-or-later
"""Focused checks of the Arch ESP staging contract, without booting a guest."""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/make_arch_grub_bundle.py"
SPEC = importlib.util.spec_from_file_location("arch_grub_bundle", SCRIPT)
BUNDLE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUNDLE)


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        kernel = self.root / "kernel"
        header = bytearray(0x238)
        header[0x1fe:0x200] = b"\x55\xaa"
        header[0x202:0x206] = b"HdrS"
        header[0x206:0x208] = b"\x0c\x02"
        header[0x211] = header[0x236] = 1
        kernel.write_bytes(header)
        initramfs = self.root / "initramfs"
        initramfs.write_bytes(b"synthetic initramfs")
        self.args = argparse.Namespace(
            kernel=kernel, initramfs=initramfs, output=self.root / "esp",
            root_partuuid="01234567-89ab-cdef-0123-456789abcdef",
            archiso_search_uuid=None, grub_script_check="check",
            grub_mkstandalone="make", grub_directory=None,
        )

    def fake_grub(self, payload):
        def run(command, *, check):
            self.assertTrue(check)
            if command[0] == "make" and payload is not None:
                output = next(x.split("=", 1)[1] for x in command if x.startswith("--output="))
                Path(output).write_bytes(payload)
            return subprocess.CompletedProcess(command, 0)
        return run

    def test_missing_or_empty_efi_never_publishes_bundle(self):
        for payload in (None, b""):
            with self.subTest(payload=payload), patch.object(BUNDLE.subprocess, "run", side_effect=self.fake_grub(payload)):
                with self.assertRaisesRegex(ValueError, "nonempty regular BOOTX64.EFI"):
                    BUNDLE.build(self.args)
                self.assertFalse(self.args.output.exists())
                self.assertEqual(list(self.root.glob(".skrillex-grub-*")), [])

    def test_symlinked_efi_is_rejected_without_reading_external_target(self):
        external = self.root / "external-efi"
        external.write_bytes(b"outside the staging tree")

        def link_grub(command, *, check):
            self.assertTrue(check)
            if command[0] == "make":
                output = next(x.split("=", 1)[1] for x in command if x.startswith("--output="))
                Path(output).symlink_to(external)
            return subprocess.CompletedProcess(command, 0)

        with patch.object(BUNDLE.subprocess, "run", side_effect=link_grub):
            with self.assertRaisesRegex(ValueError, "nonempty regular BOOTX64.EFI"):
                BUNDLE.build(self.args)
        self.assertEqual(external.read_bytes(), b"outside the staging tree")
        self.assertFalse(self.args.output.exists())
        self.assertEqual(list(self.root.glob(".skrillex-grub-*")), [])

    def test_nonempty_efi_publishes_complete_manifest(self):
        with patch.object(BUNDLE.subprocess, "run", side_effect=self.fake_grub(b"synthetic EFI")):
            BUNDLE.build(self.args)
        output = self.args.output
        self.assertEqual((output / "EFI/BOOT/BOOTX64.EFI").read_bytes(), b"synthetic EFI")
        manifest = dict(line.split("  ", 1)[::-1] for line in (output / "SHA256SUMS").read_text().splitlines())
        expected = {p.relative_to(output).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                    for p in output.rglob("*") if p.is_file() and p.name != "SHA256SUMS"}
        self.assertEqual(manifest, expected)
        self.assertEqual(len(manifest), 5)

    def test_external_command_failure_never_publishes_bundle(self):
        with patch.object(BUNDLE.subprocess, "run", side_effect=subprocess.CalledProcessError(7, ["check"])):
            with self.assertRaises(subprocess.CalledProcessError):
                BUNDLE.build(self.args)
        self.assertFalse(self.args.output.exists())
        self.assertEqual(list(self.root.glob(".skrillex-grub-*")), [])


if __name__ == "__main__":
    unittest.main()
