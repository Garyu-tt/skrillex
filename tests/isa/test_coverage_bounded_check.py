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


if __name__ == '__main__':
    unittest.main()
