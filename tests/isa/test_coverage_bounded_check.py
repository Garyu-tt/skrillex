# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa import coverage


class CoverageBoundedCheckTests(unittest.TestCase):
    def test_check_reads_only_expected_size_plus_one_byte(self):
        rendered = 'report: π\n'
        expected = rendered.encode('utf-8')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / 'report.md'
            args = ['--catalog', str(root / 'catalog.json'), '--support', str(root / 'support.json'),
                    '--repo-root', str(root), '--check', str(target)]
            original_open = Path.open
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
                        with patch.object(Path, 'open', bounded_open), \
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


    def test_check_io_failure_is_read_only_and_recoverable(self):
        rendered = 'report: π\n'
        expected = rendered.encode('utf-8')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target = root / 'report.md'
            target.write_bytes(expected)
            args = ['--catalog', str(root / 'catalog.json'), '--support', str(root / 'support.json'),
                    '--repo-root', str(root), '--check', str(target)]
            original_open = Path.open
            with patch.object(coverage, 'load_json', return_value={'forms': {}}), \
                 patch.object(coverage, 'validate_support', return_value={}), \
                 patch.object(coverage, 'render_summary', return_value=rendered):
                for phase in ('open', 'read', 'close'):
                    with self.subTest(phase=phase):
                        opened = []
                        before = target.stat()
                        message = f'injected report {phase} failure'

                        class FaultyStream:
                            def __init__(self, stream):
                                self.stream = stream

                            def __enter__(self):
                                return self

                            def read(self, size):
                                if phase == 'read':
                                    raise OSError(message)
                                return self.stream.read(size)

                            def __exit__(self, *exc):
                                self.stream.close()
                                if phase == 'close':
                                    raise OSError(message)

                        def faulty_open(path, *args, **kwargs):
                            if path != target:
                                return original_open(path, *args, **kwargs)
                            if phase == 'open':
                                raise OSError(message)
                            stream = original_open(path, *args, **kwargs)
                            opened.append(stream)
                            return FaultyStream(stream)

                        stdout, stderr = io.StringIO(), io.StringIO()
                        with patch.object(Path, 'open', faulty_open), \
                             redirect_stdout(stdout), redirect_stderr(stderr):
                            self.assertEqual(coverage.main(args), 2)
                        self.assertEqual(stdout.getvalue(), '')
                        self.assertIn(message, stderr.getvalue())
                        self.assertEqual(len(opened), 0 if phase == 'open' else 1)
                        self.assertTrue(all(stream.closed for stream in opened))
                        after = target.stat()
                        self.assertEqual((after.st_size, after.st_mtime_ns),
                                         (before.st_size, before.st_mtime_ns))
                        self.assertEqual(target.read_bytes(), expected)
                        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                            self.assertEqual(coverage.main(args), 0)


if __name__ == '__main__':
    unittest.main()
