# SPDX-License-Identifier: GPL-3.0-or-later
import gzip
import hashlib
import io
import os
from contextlib import redirect_stderr
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools.linux import make_smoke_initramfs as smoke


class PinnedInitramfsTests(unittest.TestCase):
    def test_exact_stream(self):
        init = smoke.make_init()
        data = smoke.make_pinned_profile14_initramfs(init)
        self.assertEqual(len(data), 209)
        self.assertEqual(hashlib.sha256(data).hexdigest(),
                         "1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40")
        self.assertEqual(gzip.decompress(data), smoke.make_archive(init))

    def test_changed_source_rejected(self):
        with self.assertRaises(ValueError):
            smoke.make_pinned_profile14_initramfs(smoke.make_init() + b"x")

    def test_corrupted_fixture_rejected(self):
        with patch.object(smoke, "_PINNED_PROFILE14", "AAAA"):
            with self.assertRaises(ValueError):
                smoke.make_pinned_profile14_initramfs(smoke.make_init())

    def test_normal_generator_unchanged(self):
        init = smoke.make_init()
        self.assertEqual(gzip.decompress(smoke.make_initramfs(init)),
                         smoke.make_archive(init))

    def test_same_file_is_refused_before_writing(self):
        for options in ([], ["--pinned-profile14"]):
            with self.subTest(options=options):
                args = ["make_smoke_initramfs", "archive", "--init-elf", "elf"] + options
                with patch("sys.argv", args), patch.object(Path, "samefile", return_value=True), \
                     patch.object(Path, "write_bytes") as write, redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit) as raised:
                        smoke.main()
                    self.assertEqual(raised.exception.code, 2)
                    write.assert_not_called()

    def test_distinct_new_outputs_keep_pinned_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            archive, elf = base / "archive", base / "elf"
            args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf), "--pinned-profile14"]
            with patch("sys.argv", args):
                smoke.main()
            self.assertEqual(elf.read_bytes(), smoke.make_init())
            self.assertEqual(archive.read_bytes(), smoke.make_pinned_profile14_initramfs(smoke.make_init()))


    @unittest.skipUnless(os.name == "posix", "POSIX link regression")
    def test_real_output_aliases_preserve_existing_bytes(self):
        for pinned in (False, True):
            for alias_kind in ("same", "hardlink", "symlink"):
                with self.subTest(pinned=pinned, alias_kind=alias_kind), tempfile.TemporaryDirectory() as directory:
                    archive = Path(directory) / "archive"
                    original = b"existing output must survive\x00\xff"
                    archive.write_bytes(original)
                    elf = Path(directory) / "elf"
                    if alias_kind == "same":
                        elf = archive
                    elif alias_kind == "hardlink":
                        elf.hardlink_to(archive)
                    else:
                        elf.symlink_to(archive.name)
                    before = archive.stat()
                    args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                    if pinned:
                        args.append("--pinned-profile14")
                    stderr = io.StringIO()
                    with patch("sys.argv", args), redirect_stderr(stderr):
                        with self.assertRaises(SystemExit) as raised:
                            smoke.main()
                    self.assertEqual(raised.exception.code, 2)
                    self.assertIn("output and --init-elf must be different files", stderr.getvalue())
                    self.assertEqual(archive.read_bytes(), original)
                    self.assertEqual(elf.read_bytes(), original)
                    self.assertEqual(archive.stat().st_ino, before.st_ino)
                    self.assertTrue(archive.samefile(elf))
                    self.assertEqual(elf.is_symlink(), alias_kind == "symlink")

    def test_distinct_existing_outputs_are_not_mistaken_for_aliases(self):
        for pinned in (False, True):
            with self.subTest(pinned=pinned), tempfile.TemporaryDirectory() as directory:
                archive, elf = Path(directory) / "archive", Path(directory) / "elf"
                archive.write_bytes(b"same contents")
                elf.write_bytes(b"same contents")
                args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                if pinned:
                    args.append("--pinned-profile14")
                with patch("sys.argv", args):
                    smoke.main()
                init = smoke.make_init()
                self.assertEqual(elf.read_bytes(), init)
                expected = smoke.make_pinned_profile14_initramfs(init) if pinned else smoke.make_initramfs(init)
                self.assertEqual(archive.read_bytes(), expected)
                self.assertFalse(archive.samefile(elf))

    @unittest.skipUnless(os.name == "posix", "POSIX path alias regression")
    def test_nonexistent_output_aliases_do_not_create_target(self):
        for pinned in (False, True):
            for kind in ("same", "parent", "dangling", "two-links", "directory-link"):
                with self.subTest(pinned=pinned, kind=kind), tempfile.TemporaryDirectory() as directory:
                    base = Path(directory)
                    target = base / "target"
                    nested = base / "nested"
                    nested.mkdir()
                    archive, elf = target, target
                    if kind == "parent":
                        elf = nested / ".." / target.name
                    elif kind == "dangling":
                        elf = base / "elf"
                        elf.symlink_to(target.name)
                    elif kind == "two-links":
                        archive, elf = base / "archive", base / "elf"
                        archive.symlink_to(target.name)
                        elf.symlink_to(target.name)
                    elif kind == "directory-link":
                        link = base / "link"
                        link.symlink_to(nested.name, target_is_directory=True)
                        target = nested / "target"
                        archive, elf = target, link / target.name
                    before = sorted(str(path.relative_to(base)) for path in base.rglob("*"))
                    self.assertFalse(target.exists())
                    args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                    if pinned:
                        args.append("--pinned-profile14")
                    stderr = io.StringIO()
                    with patch("sys.argv", args), redirect_stderr(stderr):
                        with self.assertRaises(SystemExit) as raised:
                            smoke.main()
                    self.assertEqual(raised.exception.code, 2)
                    self.assertIn("output and --init-elf must be different files", stderr.getvalue())
                    self.assertFalse(target.exists())
                    self.assertEqual(sorted(str(path.relative_to(base)) for path in base.rglob("*")), before)

    @unittest.skipUnless(os.name == "posix", "POSIX path alias regression")
    def test_distinct_dangling_output_links_create_distinct_files(self):
        for pinned in (False, True):
            with self.subTest(pinned=pinned), tempfile.TemporaryDirectory() as directory:
                base = Path(directory)
                archive, elf = base / "archive", base / "elf"
                archive.symlink_to("archive-target")
                elf.symlink_to("elf-target")
                args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                if pinned:
                    args.append("--pinned-profile14")
                with patch("sys.argv", args):
                    smoke.main()
                init = smoke.make_init()
                expected = smoke.make_pinned_profile14_initramfs(init) if pinned else smoke.make_initramfs(init)
                self.assertEqual((base / "archive-target").read_bytes(), expected)
                self.assertEqual((base / "elf-target").read_bytes(), init)
                self.assertTrue(archive.is_symlink())
                self.assertTrue(elf.is_symlink())
                self.assertFalse(archive.samefile(elf))

    def test_pinned_identity_failure_precedes_any_output_write(self):
        init = smoke.make_init()
        pinned = smoke.make_pinned_profile14_initramfs(init)
        # Gzip MTIME is outside the compressed CPIO payload and its CRC.
        changed = bytearray(pinned)
        changed[4] ^= 1
        self.assertEqual(len(changed), len(pinned))
        self.assertEqual(gzip.decompress(changed), gzip.decompress(pinned))
        self.assertNotEqual(hashlib.sha256(changed).digest(), hashlib.sha256(pinned).digest())
        encoded = smoke.base64.b64encode(changed).decode("ascii")
        for fault, message in (("identity", "identity mismatch"),
                               ("source", "differs from current CPIO source")):
            for existing in (False, True):
                for emit_elf in (False, True):
                    with self.subTest(fault=fault, existing=existing, emit_elf=emit_elf), tempfile.TemporaryDirectory() as directory:
                        archive, elf = Path(directory) / "archive", Path(directory) / "elf"
                        if existing:
                            archive.write_bytes(b"previous archive")
                            elf.write_bytes(b"previous ELF")
                        args = ["make_smoke_initramfs", str(archive), "--pinned-profile14"]
                        if emit_elf:
                            args += ["--init-elf", str(elf)]
                        replacement = (patch.object(smoke, "_PINNED_PROFILE14", encoded)
                                       if fault == "identity" else patch.object(smoke, "make_init", return_value=init + b"x"))
                        with replacement, patch("sys.argv", args):
                            with self.assertRaisesRegex(ValueError, message):
                                smoke.main()
                        if existing:
                            self.assertEqual(archive.read_bytes(), b"previous archive")
                            self.assertEqual(elf.read_bytes(), b"previous ELF")
                        else:
                            self.assertFalse(archive.exists())
                            self.assertFalse(elf.exists())
                        self.assertEqual(sorted(p.name for p in Path(directory).iterdir()),
                                         ["archive", "elf"] if existing else [])

    def test_pinned_base64_rejects_ignored_characters_before_writing(self):
        import binascii
        encoded = smoke._PINNED_PROFILE14
        pinned = smoke.make_pinned_profile14_initramfs(smoke.make_init())
        for extra in (" ", "\n", "!", "\t"):
            malformed = encoded[:8] + extra + encoded[8:]
            # A permissive decoder would silently recover the qualified bytes.
            self.assertEqual(smoke.base64.b64decode(malformed), pinned)
            for existing in (False, True):
                for emit_elf in (False, True):
                    with self.subTest(extra=extra, existing=existing, emit_elf=emit_elf), tempfile.TemporaryDirectory() as directory:
                        archive, elf = Path(directory) / "archive", Path(directory) / "elf"
                        if existing:
                            archive.write_bytes(b"previous archive")
                            elf.write_bytes(b"previous ELF")
                        args = ["make_smoke_initramfs", str(archive), "--pinned-profile14"]
                        if emit_elf:
                            args += ["--init-elf", str(elf)]
                        with patch.object(smoke, "_PINNED_PROFILE14", malformed), patch("sys.argv", args):
                            with self.assertRaises(binascii.Error):
                                smoke.main()
                        if existing:
                            self.assertEqual(archive.read_bytes(), b"previous archive")
                            self.assertEqual(elf.read_bytes(), b"previous ELF")
                        else:
                            self.assertFalse(archive.exists())
                            self.assertFalse(elf.exists())
                        self.assertEqual(sorted(p.name for p in Path(directory).iterdir()),
                                         ["archive", "elf"] if existing else [])

    def test_directory_destination_refused_before_writing(self):
        for pinned in (False, True):
            for existing in (False, True):
                for directory_side in ("archive", "elf"):
                    with self.subTest(pinned=pinned, existing=existing, directory_side=directory_side), tempfile.TemporaryDirectory() as directory:
                        archive, elf = Path(directory) / "archive", Path(directory) / "elf"
                        bad, other = (archive, elf) if directory_side == "archive" else (elf, archive)
                        bad.mkdir()
                        (bad / "sentinel").write_bytes(b"directory contents")
                        if existing:
                            other.write_bytes(b"previous output")
                        args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                        if pinned:
                            args.append("--pinned-profile14")
                        stderr = io.StringIO()
                        with patch("sys.argv", args), redirect_stderr(stderr):
                            with self.assertRaises(SystemExit) as raised:
                                smoke.main()
                        self.assertEqual(raised.exception.code, 2)
                        self.assertIn("must not be a directory", stderr.getvalue())
                        self.assertEqual((bad / "sentinel").read_bytes(), b"directory contents")
                        if existing:
                            self.assertEqual(other.read_bytes(), b"previous output")
                        else:
                            self.assertFalse(other.exists())


    @unittest.skipUnless(os.name == "posix", "POSIX special file regression")
    def test_nonregular_destinations_refused_before_writing(self):
        import socket
        for pinned in (False, True):
            for existing in (False, True):
                for side in ("archive", "elf"):
                    for kind in ("fifo", "fifo-link", "socket"):
                        with self.subTest(pinned=pinned, existing=existing, side=side, kind=kind), tempfile.TemporaryDirectory() as directory:
                            base = Path(directory)
                            archive, elf = base / "archive", base / "elf"
                            bad, other = (archive, elf) if side == "archive" else (elf, archive)
                            sock = None
                            try:
                                if kind == "fifo":
                                    os.mkfifo(bad)
                                elif kind == "fifo-link":
                                    os.mkfifo(base / "pipe")
                                    bad.symlink_to("pipe")
                                else:
                                    sock = socket.socket(socket.AF_UNIX)
                                    sock.bind(str(bad))
                                if existing:
                                    other.write_bytes(b"previous output")
                                before = bad.lstat()
                                args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                                if pinned:
                                    args.append("--pinned-profile14")
                                stderr = io.StringIO()
                                # Guard against hanging on FIFO writes if the preflight regresses.
                                with patch("sys.argv", args), redirect_stderr(stderr), patch.object(Path, "write_bytes", side_effect=AssertionError("unexpected write")) as write:
                                    with self.assertRaises(SystemExit) as raised:
                                        smoke.main()
                                    self.assertEqual(raised.exception.code, 2)
                                    write.assert_not_called()
                                self.assertIn("must be a regular file", stderr.getvalue())
                                self.assertEqual((bad.lstat().st_mode, bad.lstat().st_ino),
                                                 (before.st_mode, before.st_ino))
                                if existing:
                                    self.assertEqual(other.read_bytes(), b"previous output")
                                else:
                                    self.assertFalse(other.exists())
                            finally:
                                if sock is not None:
                                    sock.close()

if __name__ == "__main__":
    unittest.main()
