#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A successful GRUB tool must not silently change validated ESP inputs."""
import hashlib
import importlib.util
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location(
    "grub_bundle", Path(__file__).resolve().parents[1] / "tools/linux/make_arch_grub_bundle.py")
BUNDLE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUNDLE)


class StagedInputIntegrity(unittest.TestCase):
    def exercise(self, target=None, mutation=None, tool="mkstandalone"):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            kernel = root / "kernel"
            image = bytearray(0x238)
            image[0x1fe:0x200] = b"\x55\xaa"
            image[0x202:0x206] = b"HdrS"
            image[0x206:0x208] = b"\x0c\x02"
            image[0x211] = image[0x236] = 1
            kernel.write_bytes(image)
            initramfs = root / "initramfs"
            initramfs.write_bytes(b"synthetic initramfs")
            output = root / "out"
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs, output=output,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="mkstandalone", grub_directory=None)

            def fake_run(command, *, check):
                self.assertTrue(check)
                if command[0] == "check":
                    esp = Path(command[1]).parent
                else:
                    boot = Path(next(x.split("=", 1)[1] for x in command if x.startswith("--output=")))
                    boot.write_bytes(b"synthetic EFI")
                    esp = boot.parents[2]
                if target is not None and command[0] == tool:
                    path = esp / target
                    original = path.read_bytes()
                    if mutation == "change":
                        path.write_bytes(bytes([original[0] ^ 1]) + original[1:])
                    elif mutation == "delete":
                        path.unlink()
                    elif mutation == "symlink":
                        other = root / "identical"
                        other.write_bytes(original)
                        path.unlink()
                        path.symlink_to(other)

            with patch.object(BUNDLE.subprocess, "run", side_effect=fake_run):
                if target is None:
                    BUNDLE.build(args)
                    self.assertEqual((output / "vmlinuz-linux").read_bytes(), image)
                    self.assertEqual((output / "initramfs-linux.img").read_bytes(), initramfs.read_bytes())
                    for line in (output / "SHA256SUMS").read_text().splitlines():
                        digest, name = line.split("  ", 1)
                        self.assertEqual(hashlib.sha256((output / name).read_bytes()).hexdigest(), digest)
                else:
                    with self.assertRaisesRegex(ValueError, "staged GRUB input changed"):
                        BUNDLE.build(args)
                    self.assertFalse(output.exists())
            self.assertEqual(kernel.read_bytes(), image)
            self.assertEqual(initramfs.read_bytes(), b"synthetic initramfs")
            self.assertEqual(list(root.glob(".skrillex-grub-*")), [])

    def test_clean_publication(self):
        self.exercise()

    def test_changed_or_missing_inputs(self):
        for tool in ("check", "mkstandalone"):
            for name in ("vmlinuz-linux", "initramfs-linux.img", "skrillex-grub.cfg", "skrillex-arch.tag"):
                for mutation in ("change", "delete"):
                    with self.subTest(tool=tool, name=name, mutation=mutation):
                        self.exercise(name, mutation, tool)

    def test_identical_symlink_is_not_an_owned_input(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "link"
            try:
                path.symlink_to("missing")
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
        self.exercise("initramfs-linux.img", "symlink")


if __name__ == "__main__":
    unittest.main()
