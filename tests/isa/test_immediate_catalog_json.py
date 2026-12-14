# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject ambiguous JSON before the immediate-byte oracle consumes it."""
from pathlib import Path
import tempfile
import unittest

from check_immediate_bytes import load_catalog


class ImmediateCatalogJsonTests(unittest.TestCase):
    def test_duplicate_members_fail_at_every_depth(self):
        cases = (
            b'{"forms": [], "forms": []}',
            b'{"forms": [{"id": "bad", "id": "good"}]}',
            b'{"forms": [{"patterns": [{"raw": "bad", "raw": "good"}]}]}',
            b'{"forms": [{"patterns": [{"explicit_immediate_reads": [{"slot": 1, "slot": 0}]}]}]}',
            b'{"forms": [{"bits_by_operand_size": {"16": 17, "16": 16}}]}',
            br'{"forms": [], "\u0066orms": []}',
        )
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            for payload in cases:
                with self.subTest(payload=payload):
                    path.write_bytes(payload)
                    with self.assertRaisesRegex(ValueError, "duplicate JSON member"):
                        load_catalog(path)

    def test_non_json_constants_fail(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            for constant in (b"NaN", b"Infinity", b"-Infinity"):
                with self.subTest(constant=constant):
                    path.write_bytes(b'{"forms": [], "metadata": ' + constant + b'}')
                    with self.assertRaisesRegex(ValueError, "invalid JSON constant"):
                        load_catalog(path)

    def test_separate_objects_and_ordinary_values_are_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            path.write_bytes(b'{"forms": [{"id": "one"}, {"id": "two"}], "metadata": [null, true, false, 0, "NaN"]}')
            self.assertEqual(load_catalog(path), {
                "forms": [{"id": "one"}, {"id": "two"}],
                "metadata": [None, True, False, 0, "NaN"],
            })
