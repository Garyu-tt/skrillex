#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Only the expected regular ESP tree may be published."""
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


class StagedLayout(unittest.TestCase):
    def exercise(self, mutation=None):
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
            sentinel = root / "sentinel"
            sentinel.write_bytes(b"must not change")
            output = root / "out"
            args = SimpleNamespace(kernel=kernel, initramfs=initramfs, output=output,
                                   root_partuuid="12345678-1234-1234-1234-123456789abc",
                                   archiso_search_uuid=None, grub_script_check="check",
                                   grub_mkstandalone="mkstandalone", grub_directory=None)

            def fake_run(command, *, check):
                self.assertTrue(check)
                if command[0] == "check":
                    return
                boot = Path(next(x.split("=", 1)[1] for x in command if x.startswith("--output=")))
                boot.write_bytes(b"synthetic EFI")
                esp = boot.parents[2]
                if mutation == "extra-file":
                    (esp / "extra").write_bytes(b"unexpected")
                elif mutation == "extra-dir":
                    (boot.parent / "extra").mkdir()
                elif mutation == "manifest-file":
                    (esp / "SHA256SUMS").write_bytes(b"stale manifest")
                elif mutation == "manifest-link":
                    (esp / "SHA256SUMS").symlink_to(sentinel)
                elif mutation == "parent-link":
                    external = root / "external"
                    boot.parent.rename(external)
                    boot.parent.symlink_to(external, target_is_directory=True)

            with patch.object(BUNDLE.subprocess, "run", side_effect=fake_run):
                if mutation is None:
                    BUNDLE.build(args)
                    entries = {}
                    for line in (output / "SHA256SUMS").read_text().splitlines():
                        digest, name = line.split("  ", 1)
                        self.assertEqual(hashlib.sha256((output / name).read_bytes()).hexdigest(), digest)
                        entries[name] = digest
                    self.assertEqual(set(entries), {"EFI/BOOT/BOOTX64.EFI", "vmlinuz-linux",
                                                   "initramfs-linux.img", "skrillex-grub.cfg", "skrillex-arch.tag"})
                else:
                    with self.assertRaisesRegex(ValueError, "unexpected staged GRUB layout"):
                        BUNDLE.build(args)
                    self.assertFalse(output.exists())
            self.assertEqual(sentinel.read_bytes(), b"must not change")
            self.assertEqual(kernel.read_bytes(), image)
            self.assertEqual(initramfs.read_bytes(), b"synthetic initramfs")
            self.assertEqual(list(root.glob(".skrillex-grub-*")), [])

    def test_clean_layout(self):
        self.exercise()

    def test_unexpected_entries(self):
        for mutation in ("extra-file", "extra-dir", "manifest-file"):
            with self.subTest(mutation=mutation):
                self.exercise(mutation)

    def test_links(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            try:
                (root / "file-link").symlink_to(root / "missing")
                (root / "dir-link").symlink_to(root, target_is_directory=True)
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
        for mutation in ("manifest-link", "parent-link"):
            with self.subTest(mutation=mutation):
                self.exercise(mutation)


if __name__ == "__main__":
    unittest.main()
