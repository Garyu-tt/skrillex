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

    @unittest.skipUnless(os.name == "posix", "POSIX link regression")
    def test_missing_output_aliases_are_refused_before_creation(self):
        for pinned in (False, True):
            for alias_kind in ("same", "dotdot", "dangling-link", "linked-parent"):
                for reverse in (False, True):
                    with self.subTest(pinned=pinned, alias=alias_kind, reverse=reverse), tempfile.TemporaryDirectory() as directory:
                        base = Path(directory)
                        real = base / "real"
                        real.mkdir()
                        target = real / "new"
                        alias = target
                        if alias_kind == "dotdot":
                            (real / "child").mkdir()
                            alias = real / "child" / ".." / "new"
                        elif alias_kind == "dangling-link":
                            alias = base / "link"
                            alias.symlink_to(Path("real") / "new")
                        elif alias_kind == "linked-parent":
                            link = base / "link"
                            link.symlink_to("real", target_is_directory=True)
                            alias = link / "new"
                        before = sorted(str(p.relative_to(base)) for p in base.rglob("*"))
                        output, elf = (alias, target) if reverse else (target, alias)
                        args = ["make_smoke_initramfs", str(output), "--init-elf", str(elf)]
                        if pinned:
                            args.append("--pinned-profile14")
                        stderr = io.StringIO()
                        with patch("sys.argv", args), redirect_stderr(stderr):
                            with self.assertRaises(SystemExit) as raised:
                                smoke.main()
                        self.assertEqual(raised.exception.code, 2)
                        self.assertIn("output and --init-elf must be different files", stderr.getvalue())
                        self.assertFalse(target.exists())
                        self.assertEqual(sorted(str(p.relative_to(base)) for p in base.rglob("*")), before)
                        if alias_kind == "dangling-link":
                            self.assertEqual(alias.readlink(), Path("real") / "new")
                        elif alias_kind == "linked-parent":
                            self.assertEqual(link.readlink(), Path("real"))

    @unittest.skipUnless(os.name == "posix", "POSIX link regression")
    def test_distinct_missing_outputs_through_linked_parent(self):
        for pinned in (False, True):
            with self.subTest(pinned=pinned), tempfile.TemporaryDirectory() as directory:
                base = Path(directory)
                real, link = base / "real", base / "link"
                real.mkdir()
                link.symlink_to("real", target_is_directory=True)
                archive, elf = real / "archive", link / "elf"
                args = ["make_smoke_initramfs", str(archive), "--init-elf", str(elf)]
                if pinned:
                    args.append("--pinned-profile14")
                with patch("sys.argv", args):
                    smoke.main()
                init = smoke.make_init()
                expected = smoke.make_pinned_profile14_initramfs(init) if pinned else smoke.make_initramfs(init)
                self.assertEqual(archive.read_bytes(), expected)
                self.assertEqual((real / "elf").read_bytes(), init)
                self.assertFalse(archive.samefile(elf))
                self.assertEqual(link.readlink(), Path("real"))

if __name__ == "__main__":
    unittest.main()
