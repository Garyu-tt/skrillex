# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import tempfile
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix, main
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

    def test_family_stage_totals_match_individual_rows(self):
        report = build_gap_matrix(self.catalog, self.support, ROOT)
        stages = ("decode", "semantics", "translation", "verification")
        states = ("missing", "partial", "implemented_unverified", "verified",
                  "unsupported_by_design")
        self.assertEqual(report["entry_count"], 3)
        self.assertEqual([(f["extension"], f["category"], f["entries"])
                          for f in report["families"]],
                         [("AVX", "SIMD", 1), ("BASE", "BINARY", 2)])
        for stage in stages:
            for family in report["families"]:
                rows = [r for r in report["forms"]
                        if (r["extension"], r["category"]) ==
                        (family["extension"], family["category"])]
                expected = {state: sum(r["stages"][stage]["state"] == state
                                       for r in rows) for state in states}
                self.assertEqual(family["stage_counts"][stage], expected)
                self.assertEqual(sum(expected.values()), family["entries"])
            self.assertEqual(report["stage_counts"][stage], {
                state: sum(f["stage_counts"][stage][state]
                           for f in report["families"]) for state in states})
            self.assertEqual(sum(report["stage_counts"][stage].values()), 3)
        self.assertEqual(report["families"][1]["stage_counts"]["translation"], {
            "missing": 1, "partial": 0, "implemented_unverified": 0,
            "verified": 0, "unsupported_by_design": 1})

    def test_empty_catalog_has_explicit_zero_counts(self):
        self.catalog["forms"] = []
        self.support["forms"] = {}
        report = build_gap_matrix(self.catalog, self.support, ROOT)
        self.assertEqual(report["entry_count"], 0)
        self.assertEqual(report["forms"], [])
        self.assertEqual(report["families"], [])
        zero_counts = dict.fromkeys(("missing", "partial", "implemented_unverified",
                                    "verified", "unsupported_by_design"), 0)
        self.assertEqual(report["stage_counts"], dict.fromkeys(
            ("decode", "semantics", "translation", "verification"), zero_counts))

    def test_missing_family_fields_have_consistent_unspecified_group(self):
        first, second, third = self.catalog["forms"]
        del first["extension"]
        first["category"] = None
        second["extension"] = ""
        del second["category"]
        report = build_gap_matrix(self.catalog, self.support, ROOT)
        rows = {row["id"]: row for row in report["forms"]}
        for form in (first, second):
            row = rows[form["id"]]
            self.assertEqual((row["extension"], row["category"]),
                             ("UNSPECIFIED", "UNSPECIFIED"))
        self.assertEqual((rows[third["id"]]["extension"], rows[third["id"]]["category"]),
                         ("AVX", "SIMD"))
        groups = {(g["extension"], g["category"]): g for g in report["families"]}
        self.assertEqual(set(groups), {("AVX", "SIMD"), ("UNSPECIFIED", "UNSPECIFIED")})
        unspecified = groups[("UNSPECIFIED", "UNSPECIFIED")]
        self.assertEqual(unspecified["entries"], 2)
        self.assertEqual(unspecified["stage_counts"]["decode"]["partial"], 1)
        self.assertEqual(unspecified["stage_counts"]["decode"]["missing"], 1)
        self.assertEqual(unspecified["stage_counts"]["translation"]["unsupported_by_design"], 1)

    def test_cli_writes_deterministic_json_to_nested_output(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            support = root / "support.json"
            output = root / "reports" / "gap.json"
            support.write_text(json.dumps(self.support), encoding="utf-8")
            args = ["--catalog", str(catalog), "--support", str(support),
                    "--repo-root", str(ROOT), "--output", str(output)]
            outputs = []
            for forms in (self.catalog["forms"], list(reversed(self.catalog["forms"]))):
                fixture = dict(self.catalog, forms=forms)
                catalog.write_text(json.dumps(fixture), encoding="utf-8")
                before = (catalog.read_bytes(), support.read_bytes())
                with redirect_stdout(io.StringIO()) as log:
                    self.assertEqual(main(args), 0)
                self.assertIn("Catalog scope all: 3 exact entries", log.getvalue())
                self.assertEqual((catalog.read_bytes(), support.read_bytes()), before)
                outputs.append(output.read_bytes())
            self.assertEqual(outputs[0], outputs[1])
            self.assertTrue(outputs[0].endswith(b"\n"))
            self.assertEqual(json.loads(outputs[0]),
                             build_gap_matrix(self.catalog, self.support, ROOT))

    def test_deterministic_order_and_no_unknown_ids(self):
        expected = build_gap_matrix(self.catalog, self.support, ROOT)
        self.catalog["forms"].reverse()
        self.assertEqual(expected, build_gap_matrix(self.catalog, self.support, ROOT))
        self.support["forms"]["unknown"] = {}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            build_gap_matrix(self.catalog, self.support, ROOT)


if __name__ == "__main__":
    unittest.main()
