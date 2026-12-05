# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix
from tools.isa.xed_model import XedFormatError


class GapMatrixTests(unittest.TestCase):
    def setUp(self):
        self.source = {"name": "intel-xed", "revision": "fixture"}
        self.catalog = {"schema_version": 1, "architecture": "x86",
                        "catalog_state": "catalogued", "scope": "all", "source": self.source,
                        "forms": [
                            {"id": "b", "state": "catalogued", "iclass": "ADD",
                             "extension": "BASE", "category": "BINARY", "patterns": ["b"]},
                            {"id": "a", "state": "catalogued", "iclass": "ADD",
                             "extension": "BASE", "category": "BINARY", "patterns": ["a"]},
                            {"id": "c", "state": "catalogued", "iclass": "VADDPS",
                             "extension": "AVX", "category": "SIMD"}]}
        missing = {"state": "missing", "evidence": []}
        partial = {"state": "partial", "evidence": ["code:tools/isa/gaps.py"]}
        excluded = {"state": "unsupported_by_design", "evidence": [], "rationale": "fixture"}
        self.support = {"schema_version": 1, "architecture": "x86", "catalog_source": self.source,
                        "forms": {"a": {"decode": partial, "semantics": missing,
                                        "translation": excluded, "verification": missing}}}

    def test_keeps_unclaimed_forms_and_exact_stage_states(self):
        report = build_gap_matrix(self.catalog, self.support, ROOT)
        rows = {row["id"]: row for row in report["forms"]}
        self.assertEqual(set(rows), {"a", "b", "c"})
        self.assertEqual(rows["a"]["stages"]["decode"]["state"], "partial")
        self.assertEqual(rows["b"]["stages"]["decode"]["state"], "missing")
        self.assertEqual(rows["a"]["patterns"], ["a"])
        self.assertEqual(rows["a"]["excluded_stages"], ["translation"])
        self.assertNotIn("translation", rows["a"]["work_stages"])
        self.assertIn("translation", rows["b"]["work_stages"])
        self.assertEqual(report["stage_counts"]["decode"]["missing"], 2)
        self.assertEqual(report["stage_counts"]["decode"]["partial"], 1)
        self.assertEqual(report["stage_counts"]["decode"]["verified"], 0)
        self.assertEqual(sum(g["entries"] for g in report["families"]), 3)

    def test_deterministic_order_and_no_unknown_ids(self):
        expected = build_gap_matrix(self.catalog, self.support, ROOT)
        self.catalog["forms"].reverse()
        self.assertEqual(expected, build_gap_matrix(self.catalog, self.support, ROOT))
        self.support["forms"]["unknown"] = {}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            build_gap_matrix(self.catalog, self.support, ROOT)



    def test_rejects_invalid_scope_and_classification(self):
        for value in (None, '', 'ALL', 'unknown', False, 1, [], {}):
            with self.subTest(scope=value):
                catalog = deepcopy(self.catalog)
                catalog['scope'] = value
                with self.assertRaisesRegex(XedFormatError, 'catalog.scope'):
                    build_gap_matrix(catalog, self.support, ROOT)
        for key in ('iclass', 'extension', 'category'):
            for value in (False, 1, [], {}, ' padded ', '   '):
                with self.subTest(field=key, value=value):
                    catalog = deepcopy(self.catalog)
                    catalog['forms'][0][key] = value
                    with self.assertRaisesRegex(XedFormatError, key):
                        build_gap_matrix(catalog, self.support, ROOT)
        for value in (None, ''):
            catalog = deepcopy(self.catalog)
            catalog['forms'][0]['iclass'] = value
            with self.assertRaisesRegex(XedFormatError, 'iclass'):
                build_gap_matrix(catalog, self.support, ROOT)

    def test_optional_classification_and_valid_scope(self):
        for scope in ('base', 'all'):
            for value in (None, ''):
                catalog = deepcopy(self.catalog)
                catalog['scope'] = scope
                catalog['forms'][0]['extension'] = value
                catalog['forms'][0].pop('category')
                report = build_gap_matrix(catalog, self.support, ROOT)
                row = next(row for row in report['forms'] if row['id'] == 'b')
                self.assertEqual(report['catalog_scope'], scope)
                self.assertEqual(row['extension'], 'UNSPECIFIED')
                self.assertEqual(row['category'], 'UNSPECIFIED')
                family = next(f for f in report['families']
                              if (f['extension'], f['category']) == ('UNSPECIFIED', 'UNSPECIFIED'))
                self.assertEqual(family['entries'], 1)


if __name__ == "__main__":
    unittest.main()
