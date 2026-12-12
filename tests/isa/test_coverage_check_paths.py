# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stderr, redirect_stdout
import io
import os
from pathlib import Path
import stat
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa import coverage


class CoverageCheckPathTests(unittest.TestCase):
    def check(self, root, target, *, should_open):
        args = ['--catalog', str(root / 'catalog.json'), '--support', str(root / 'support.json'),
                '--repo-root', str(root), '--check', str(target)]
        original_open = Path.open
        opened = []

        def guarded_open(path, *args, **kwargs):
            if path == target:
                opened.append(path)
                self.assertTrue(should_open, 'nonregular report must not be opened')
                self.assertEqual(args, ('rb',))
            return original_open(path, *args, **kwargs)

        stderr = io.StringIO()
        with patch.object(coverage, 'load_json', return_value={'forms': {}}), \
             patch.object(coverage, 'validate_support', return_value={}), \
             patch.object(coverage, 'render_summary', return_value='report\n'), \
             patch.object(Path, 'open', guarded_open), \
             redirect_stdout(io.StringIO()), redirect_stderr(stderr):
            status = coverage.main(args)
        self.assertEqual(status, 0 if should_open else 2)
        self.assertEqual(opened, [target] if should_open else [])
        if not should_open:
            self.assertIn('coverage summary is stale', stderr.getvalue())

    def test_missing_and_directory_are_not_opened_or_created(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            missing = root / 'missing' / 'report.md'
            self.check(root, missing, should_open=False)
            self.assertFalse(missing.parent.exists())
            target = root / 'directory.md'
            target.mkdir()
            child = target / 'sentinel'
            child.write_bytes(b'keep')
            self.check(root, target, should_open=False)
            self.assertEqual(list(target.iterdir()), [child])
            self.assertEqual(child.read_bytes(), b'keep')

    @unittest.skipUnless(hasattr(os, 'mkfifo'), 'requires POSIX FIFO')
    def test_fifo_is_refused_without_opening(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / 'report.md'
            os.mkfifo(target)
            before = target.lstat()
            self.check(root, target, should_open=False)
            after = target.lstat()
            self.assertTrue(stat.S_ISFIFO(after.st_mode))
            self.assertEqual((after.st_dev, after.st_ino), (before.st_dev, before.st_ino))

    def test_symlink_check_does_not_change_link_or_referent(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            actual = root / 'actual.md'
            actual.write_bytes(b'report\n')
            target = root / 'report.md'
            try:
                target.symlink_to(actual.name)
            except (OSError, NotImplementedError) as error:
                self.skipTest(f'symlinks unavailable: {error}')
            before = actual.stat()
            self.check(root, target, should_open=True)
            after = actual.stat()
            self.assertEqual((after.st_size, after.st_mtime_ns), (before.st_size, before.st_mtime_ns))
            self.assertEqual(actual.read_bytes(), b'report\n')
            self.assertEqual(target.readlink(), Path(actual.name))
            actual.unlink()
            self.check(root, target, should_open=False)
            self.assertEqual(target.readlink(), Path(actual.name))
            self.assertFalse(actual.exists())


if __name__ == '__main__':
    unittest.main()
