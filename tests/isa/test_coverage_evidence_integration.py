# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa.coverage import _validate_evidence
from tools.isa.xed_model import XedFormatError


class EvidenceTests(unittest.TestCase):
    def test_nonblank_details(self):
        for kind in ('hardware', 'command', 'external', 'test', 'code'):
            for suffix in ('', ' \t'):
                with self.subTest(kind=kind, suffix=suffix):
                    with self.assertRaisesRegex(XedFormatError, 'evidence detail must be non-empty'):
                        _validate_evidence([kind+':'+suffix], 'a.decode', Path('.'))

    def test_path_errors(self):
        for kind in ('test', 'code'):
            for error in (OSError('I/O'), RuntimeError('symlink loop'), ValueError('bad path')):
                with self.subTest(kind=kind, error=type(error)), patch.object(Path, 'resolve', side_effect=error):
                    with self.assertRaisesRegex(XedFormatError, 'invalid evidence path'):
                        _validate_evidence([kind+':synthetic.py'], 'a.decode', Path('.'))
            with TemporaryDirectory() as directory:
                root = Path(directory).resolve()
                with patch.object(Path, 'is_file', side_effect=OSError('I/O')):
                    with self.assertRaisesRegex(XedFormatError, 'invalid evidence path'):
                        _validate_evidence([kind+':synthetic.py'], 'a.decode', root)

    def test_valid_paths_collected_for_alias_protection(self):
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            for filename in ('test.py', 'code.py'):
                (root/filename).write_text('pass\n', encoding='utf-8')
            local_paths = set()
            evidence = ['test:test.py::case', 'code:code.py', 'hardware:synthetic', 'command:make test', 'external:reference']
            self.assertEqual(_validate_evidence(evidence, 'a.decode', root, local_paths), evidence)
            self.assertEqual(local_paths, {root/'test.py', root/'code.py'})
            for item in ('test:missing.py', 'code:../outside.py', 'test:bad\0path'):
                with self.subTest(item=item), self.assertRaises(XedFormatError):
                    _validate_evidence([item], 'a.decode', root, set())


if __name__ == '__main__':
    unittest.main()
