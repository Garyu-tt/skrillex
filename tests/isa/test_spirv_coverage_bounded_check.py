# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stderr, redirect_stdout
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa import spirv_coverage as coverage


class SpirvCoverageBoundedCheckTests(unittest.TestCase):
    def test_check_reads_only_expected_size_plus_one_byte(self):
        rendered = 'report: π\n'
        expected = rendered.encode('utf-8')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / 'report.md'
            args = ['--catalog', str(root / 'catalog.json'), '--support', str(root / 'support.json'),
                    '--repo-root', str(root), '--check', str(target)]
            original_open = open
            reads = []

            def bounded_open(path, *args, **kwargs):
                stream = original_open(path, *args, **kwargs)
                if path != target:
                    return stream
                original_read = stream.read

                def bounded_read(size=-1):
                    reads.append(size)
                    self.assertGreaterEqual(size, 0, 'unbounded report read')
                    self.assertLessEqual(size, len(expected) + 1)
                    return original_read(size)

                stream.read = bounded_read
                return stream

            with patch.object(coverage, 'load_json', return_value={'forms': {}}), \
                 patch.object(coverage, 'validate_support', return_value={}), \
                 patch.object(coverage, 'render_summary', return_value=rendered):
                for data, size, status in [(expected, len(expected), 0),
                                           (expected[:-1], len(expected)-1, 2),
                                           (b'X'+expected[1:], len(expected), 2),
                                           (expected+b'X', len(expected)+1, 2),
                                           (expected, 16*1024*1024, 2)]:
                    with self.subTest(size=size, data=data):
                        with target.open('wb') as stream:
                            stream.write(data)
                            stream.truncate(size)
                        before = target.stat()
                        reads.clear()
                        stderr = io.StringIO()
                        with patch.object(coverage, 'open', bounded_open, create=True), \
                             redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                            self.assertEqual(coverage.main(args), status)
                        self.assertEqual(reads, [len(expected)+1])
                        if status:
                            self.assertIn('coverage summary is stale', stderr.getvalue())
                        after = target.stat()
                        self.assertEqual((after.st_size, after.st_mtime_ns),
                                         (before.st_size, before.st_mtime_ns))
                        with target.open('rb') as stream:
                            self.assertEqual(stream.read(len(data)), data)


    @unittest.skipUnless(hasattr(os, 'mkfifo') and hasattr(os, 'O_NONBLOCK'),
                         'requires POSIX FIFO support')
    def test_check_refuses_fifo_substituted_after_path_check(self):
        # A subprocess timeout makes this regression safe even if the
        # nonblocking open is accidentally removed.
        worker = r"""
from contextlib import redirect_stderr
import io
import os
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch
from tools.isa import spirv_coverage as coverage

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    target = root / 'report.md'
    target.write_bytes(b'report')
    args = ['--catalog', str(root / 'catalog.json'), '--support', str(root / 'support.json'),
            '--repo-root', str(root), '--check', str(target)]
    original_is_file = Path.is_file
    def swap(path):
        regular = original_is_file(path)
        if path == target and regular:
            path.unlink()
            os.mkfifo(path)
        return regular
    stderr = io.StringIO()
    with patch.object(coverage, 'load_json', return_value={'forms': {}}), \
         patch.object(coverage, 'validate_support', return_value={}), \
         patch.object(coverage, 'render_summary', return_value='report'), \
         patch.object(Path, 'is_file', swap), redirect_stderr(stderr):
        if coverage.main(args) != 2:
            raise RuntimeError('expected stale status')
    if 'coverage summary is stale' not in stderr.getvalue() or not target.is_fifo():
        raise RuntimeError(stderr.getvalue())
"""
        result = subprocess.run([sys.executable, '-c', worker], cwd=ROOT,
                                capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
