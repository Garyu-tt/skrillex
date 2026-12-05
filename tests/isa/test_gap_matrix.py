# SPDX-License-Identifier: GPL-3.0-or-later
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

    def test_requires_nonempty_catalog_source_identity(self):
        source = dict(self.source)
        for key in ("name", "revision"):
            for bad in (None, "", " \t", False, 1, [], {}):
                with self.subTest(key=key, bad=bad):
                    invalid = dict(source, **{key: bad})
                    self.catalog["source"] = invalid
                    self.support["catalog_source"] = dict(invalid)
                    with self.assertRaisesRegex(XedFormatError, f"source.{key} must be non-empty text"):
                        build_gap_matrix(self.catalog, self.support, ROOT)
            for missing_from in ("catalog", "support", "both"):
                with self.subTest(key=key, missing_from=missing_from):
                    c, s = dict(source), dict(source)
                    if missing_from != "support":
                        c.pop(key)
                    if missing_from != "catalog":
                        s.pop(key)
                    self.catalog["source"], self.support["catalog_source"] = c, s
                    with self.assertRaisesRegex(XedFormatError, f"source.{key} must be non-empty text"):
                        build_gap_matrix(self.catalog, self.support, ROOT)
        self.catalog["source"] = source
        self.support["catalog_source"] = dict(source)
        self.assertEqual(build_gap_matrix(self.catalog, self.support, ROOT)["entry_count"], 3)
        for key in ("name", "revision"):
            self.support["catalog_source"] = dict(source, **{key: "different"})
            with self.assertRaisesRegex(XedFormatError, "does not match catalog"):
                build_gap_matrix(self.catalog, self.support, ROOT)

    def test_deterministic_order_and_no_unknown_ids(self):
        expected = build_gap_matrix(self.catalog, self.support, ROOT)
        self.catalog["forms"].reverse()
        self.assertEqual(expected, build_gap_matrix(self.catalog, self.support, ROOT))
        self.support["forms"]["unknown"] = {}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            build_gap_matrix(self.catalog, self.support, ROOT)


if __name__ == "__main__":
    unittest.main()
