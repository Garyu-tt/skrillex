# SPDX-License-Identifier: GPL-3.0-or-later
"""The immediate byte oracle must not silently discard duplicate JSON members."""
from pathlib import Path
import tempfile
import unittest

from check_immediate_bytes import load_catalog


class ImmediateCatalogJsonTests(unittest.TestCase):
    def test_unique_nested_members(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            path.write_text('{"forms":[{"id":"a"},{"id":"b"}]}', encoding="utf-8")
            self.assertEqual(load_catalog(path), {"forms": [{"id": "a"}, {"id": "b"}]})

    def test_duplicate_members_fail_at_any_depth(self):
        samples = [
            '{"forms":[],"forms":[]}',
            '{"forms":[{"id":"wrong","id":"right"}]}',
            '{"forms":[{"patterns":[],"patterns":[]}]}',
            '{"forms":[{"patterns":[{"explicit_immediate_reads":[],"explicit_immediate_reads":[]}]}]}',
            '{"forms":[{"slot":1,"slot":0}]}',
            '{"forms":[{"bits_by_operand_size":{"16":17,"16":16}}]}',
            r'{"forms":[],"f\u006frms":[]}',
        ]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            for sample in samples:
                with self.subTest(sample=sample):
                    path.write_text(sample, encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, "duplicate JSON member"):
                        load_catalog(path)
