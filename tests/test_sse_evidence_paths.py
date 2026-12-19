#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Portable path contract for the masked SSE evidence verifier."""
import json
from pathlib import Path, PurePosixPath
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from verify_sse_softfloat_evidence import relative


class EvidencePaths(unittest.TestCase):
    def test_reject_ambiguous_and_outside_paths(self):
        for name in (
            '', '.', '..', '../outside', 'safe/../outside',
            '/outside', 'safe//file', 'safe/./file', 'safe/file/',
            r'..\outside', r'safe\..\outside', r'\outside',
            r'\\host\share\file', 'C:/outside', 'C:outside',
            'safe/file:stream', 'safe/dir./file', 'safe/dir /file',
            'safe/file.', 'safe/file ', 'safe/\x00file', 'safe/\nfile',
        ):
            with self.subTest(name=name), self.assertRaisesRegex(SystemExit, 'unsafe evidence path'):
                relative(name)

    def test_accept_current_sealed_inventory(self):
        evidence = ROOT / 'docs/evidence/p1-sse-softfloat-20261218'
        manifest = json.loads((evidence / 'evidence-manifest.json').read_text(encoding='utf-8'))
        freeze = json.loads((evidence / 'source-freeze.json').read_text(encoding='utf-8'))
        names = list(manifest['artifacts']) + list(freeze['source_files'])
        self.assertGreater(len(names), 146)
        for name in names:
            with self.subTest(name=name):
                self.assertEqual(relative(name), PurePosixPath(name))


if __name__ == '__main__':
    unittest.main()
