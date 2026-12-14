# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import hashlib
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from make_arch_grub_bundle import build


class GrubOutputTests(unittest.TestCase):
    def test_success_exit_requires_actual_boot_file(self):
        for mode in ("missing", "empty", "directory", "symlink", "regular", "late-directory", "late-symlink"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                kernel = root / "kernel"
                header = bytearray(0x238)
                header[0x1fe:0x200] = b"\x55\xaa"
                header[0x202:0x206] = b"HdrS"
                header[0x206:0x208] = b"\x0c\x02"
                header[0x211] = header[0x236] = 1
                kernel.write_bytes(header)
                initramfs = root / "initramfs"
                initramfs.write_bytes(b"synthetic initramfs")
                args = argparse.Namespace(kernel=kernel, initramfs=initramfs,
                    output=root / "output", root_partuuid="12345678-1234-1234-1234-123456789abc",
                    archiso_search_uuid=None, grub_directory=None,
                    grub_mkstandalone="mkstandalone", grub_script_check="script-check")

                def run(command, *, check):
                    self.assertTrue(check)
                    if command[0] != "mkstandalone":
                        return
                    boot = Path(next(x.split("=", 1)[1] for x in command if x.startswith("--output=")))
                    if mode == "empty":
                        boot.touch()
                    elif mode == "directory":
                        boot.mkdir()
                    elif mode == "symlink":
                        try:
                            boot.symlink_to(initramfs)
                        except (OSError, NotImplementedError):
                            self.skipTest("symlink creation unavailable")
                    elif mode in ("regular", "late-directory", "late-symlink"):
                        boot.write_bytes(b"synthetic EFI fixture")
                        if mode == "late-directory":
                            args.output.mkdir()
                        elif mode == "late-symlink":
                            try:
                                args.output.symlink_to(root / "absent", target_is_directory=True)
                            except (OSError, NotImplementedError):
                                self.skipTest("symlink creation unavailable")

                with patch("subprocess.run", side_effect=run):
                    if mode == "regular":
                        build(args)
                        boot = args.output / "EFI/BOOT/BOOTX64.EFI"
                        digest = hashlib.sha256(boot.read_bytes()).hexdigest()
                        self.assertIn(digest + "  EFI/BOOT/BOOTX64.EFI\n",
                                      (args.output / "SHA256SUMS").read_text())
                    elif mode.startswith("late-"):
                        with self.assertRaisesRegex(FileExistsError, "refusing to overwrite"):
                            build(args)
                        if mode == "late-directory":
                            self.assertTrue(args.output.is_dir())
                            self.assertEqual(list(args.output.iterdir()), [])
                        else:
                            self.assertTrue(args.output.is_symlink())
                            self.assertEqual(args.output.readlink(), root / "absent")
                            self.assertFalse((root / "absent").exists())
                    else:
                        with self.assertRaisesRegex(ValueError, "nonempty regular BOOTX64.EFI"):
                            build(args)
                        self.assertFalse(args.output.exists())
                self.assertEqual(list(root.glob(".skrillex-grub-*")), [])
                self.assertEqual(initramfs.read_bytes(), b"synthetic initramfs")
                self.assertEqual(kernel.read_bytes(), header)


if __name__ == "__main__":
    unittest.main()
