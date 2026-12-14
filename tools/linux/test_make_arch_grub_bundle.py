# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import hashlib
import os
import subprocess
import sys
from pathlib import Path
import signal
import tempfile
import unittest
from unittest.mock import patch

import make_arch_grub_bundle as bundle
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


class StagedInputTests(unittest.TestCase):
    def test_copied_boot_inputs_are_validated_before_grub(self):
        for mode in ("kernel", "initramfs", "valid"):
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
                original_copy = bundle.copy_regular
                def copy(source, destination):
                    if (mode == "kernel" and source == kernel) or (mode == "initramfs" and source == initramfs):
                        source.write_bytes(b"")
                    return original_copy(source, destination)
                def run(command, *, check):
                    self.assertTrue(check)
                    if command[0] == "mkstandalone":
                        boot = Path(next(x.split("=", 1)[1] for x in command if x.startswith("--output=")))
                        boot.write_bytes(b"synthetic EFI")
                with patch.object(bundle, "copy_regular", side_effect=copy), patch("subprocess.run", side_effect=run) as grub:
                    if mode == "valid":
                        build(args)
                        self.assertEqual((args.output / "vmlinuz-linux").read_bytes(), header)
                        self.assertEqual((args.output / "initramfs-linux.img").read_bytes(), b"synthetic initramfs")
                        self.assertEqual(grub.call_count, 2)
                    else:
                        with self.assertRaises(ValueError):
                            build(args)
                        grub.assert_not_called()
                        self.assertFalse(args.output.exists())
                    self.assertEqual(list(root.glob(".skrillex-grub-*")), [])


class KernelInputTests(unittest.TestCase):
    def test_kernel_path_type(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            valid = root / 'kernel'
            header = bytearray(0x238)
            header[0x1fe:0x200] = b'\x55\xaa'
            header[0x202:0x206] = b'HdrS'
            header[0x206:0x208] = b'\x0c\x02'
            header[0x211] = header[0x236] = 1
            valid.write_bytes(header)
            paths = [(valid, True), (root, False), (root / 'missing', False)]
            if hasattr(os, 'mkfifo'):
                fifo = root / 'fifo'
                os.mkfifo(fifo)
                paths.append((fifo, False))
                link = root / 'fifo-link'
                link.symlink_to(fifo)
                paths.append((link, False))
                good_link = root / 'kernel-link'
                good_link.symlink_to(valid)
                paths.append((good_link, True))
            for path, accepted in paths:
                with self.subTest(path=path.name):
                    code = ('from pathlib import Path; from make_arch_grub_bundle import require_x64_bzimage; '
                            'import sys; require_x64_bzimage(Path(sys.argv[1]))')
                    cmd = [sys.executable] + (['-O'] if sys.flags.optimize else []) + ['-c', code, str(path)]
                    result = subprocess.run(cmd, cwd=Path(__file__).resolve().parent,
                                            capture_output=True, text=True, timeout=10)
                    if accepted:
                        self.assertEqual(result.returncode, 0, result.stderr)
                    else:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn('must be a regular file', result.stderr)



@unittest.skipUnless(hasattr(os, 'mkfifo') and hasattr(os, 'O_NONBLOCK') and hasattr(signal, 'SIGALRM'), 'POSIX FIFO required')
class InputSwapTests(unittest.TestCase):
    def setUp(self):
        def expired(signum, frame):
            raise TimeoutError('FIFO input did not fail promptly')
        previous = signal.signal(signal.SIGALRM, expired)
        self.addCleanup(signal.signal, signal.SIGALRM, previous)
        self.addCleanup(signal.alarm, 0)
        signal.alarm(5)

    def test_fifo_replacement_after_type_check(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'kernel'
            header = bytearray(0x238)
            header[0x1fe:0x200] = b'\x55\xaa'
            header[0x202:0x206] = b'HdrS'
            header[0x206:0x208] = b'\x0c\x02'
            header[0x211] = header[0x236] = 1
            source.write_bytes(header)
            original = Path.is_file
            def check(path):
                result = original(path)
                if path == source and result:
                    path.unlink()
                    os.mkfifo(path)
                return result
            with patch.object(Path, 'is_file', check):
                with self.assertRaisesRegex(ValueError, 'must be a regular file'):
                    bundle.require_x64_bzimage(source)

    def test_copy_rejects_fifo_replacement_and_preserves_regular_bytes(self):
        for victim in ('kernel', 'initramfs', None):
            with self.subTest(victim=victim), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                kernel, initramfs = root / 'kernel', root / 'initramfs'
                header = bytearray(0x238)
                header[0x1fe:0x200] = b'\x55\xaa'
                header[0x202:0x206] = b'HdrS'
                header[0x206:0x208] = b'\x0c\x02'
                header[0x211] = header[0x236] = 1
                kernel.write_bytes(header)
                initramfs.write_bytes(b'initramfs')
                args = argparse.Namespace(kernel=kernel, initramfs=initramfs,
                    output=root / 'output', root_partuuid='12345678-1234-1234-1234-123456789abc',
                    archiso_search_uuid=None, grub_directory=None,
                    grub_mkstandalone='mkstandalone', grub_script_check='script-check')
                original = bundle.copy_regular
                def copy(source, destination):
                    if source.name == victim:
                        source.unlink()
                        os.mkfifo(source)
                    return original(source, destination)
                def run(command, *, check):
                    if command[0] == 'mkstandalone':
                        Path(next(x.split('=', 1)[1] for x in command if x.startswith('--output='))).write_bytes(b'efi')
                with patch.object(bundle, 'copy_regular', copy), patch('subprocess.run', side_effect=run) as grub:
                    if victim:
                        with self.assertRaisesRegex(ValueError, 'must be a regular file'):
                            bundle.build(args)
                        grub.assert_not_called()
                        self.assertFalse(args.output.exists())
                    else:
                        bundle.build(args)
                        self.assertEqual((args.output / 'vmlinuz-linux').read_bytes(), header)
                        self.assertEqual((args.output / 'initramfs-linux.img').read_bytes(), b'initramfs')
                    self.assertEqual(list(root.glob('.skrillex-grub-*')), [])


if __name__ == "__main__":
    unittest.main()
