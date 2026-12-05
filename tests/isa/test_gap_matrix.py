# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import unittest
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix
from tools.isa.coverage import _validate_evidence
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

    def test_empty_evidence_details_do_not_count_as_support(self):
        for kind in ("hardware", "command", "external", "test", "code"):
            for suffix in ("", " \t"):
                with self.subTest(kind=kind, suffix=suffix):
                    self.support["forms"]["a"]["decode"] = {
                        "state": "verified", "evidence": [kind + ":" + suffix]
                    }
                    with self.assertRaisesRegex(XedFormatError, "evidence detail must be non-empty"):
                        build_gap_matrix(self.catalog, self.support, ROOT)

    def test_nonempty_evidence_details_are_preserved(self):
        for evidence in ("hardware:synthetic fixture", "command:make test",
                         "external:synthetic reference", "test:tests/isa/test_gap_matrix.py",
                         "code:tools/isa/gaps.py"):
            with self.subTest(evidence=evidence):
                self.support["forms"]["a"]["decode"] = {
                    "state": "partial", "evidence": [evidence]
                }
                report = build_gap_matrix(self.catalog, self.support, ROOT)
                row = next(row for row in report["forms"] if row["id"] == "a")
                self.assertEqual(row["stages"]["decode"]["evidence"], [evidence])


    def test_catalog_and_overlay_require_nonblank_source_provenance(self):
        for key in ("name", "revision"):
            for invalid in (None, "", " \t", 123, True, [], {}):
                for target in ("both", "catalog", "support"):
                    with self.subTest(key=key, invalid=invalid, target=target):
                        catalog = {**self.catalog, "source": dict(self.source)}
                        support = {**self.support, "catalog_source": dict(self.source)}
                        for name, source in (("catalog", catalog["source"]),
                                             ("support", support["catalog_source"])):
                            if target in (name, "both"):
                                source[key] = invalid
                        with self.assertRaisesRegex(XedFormatError, "must be non-empty text"):
                            build_gap_matrix(catalog, support, ROOT)
            catalog = {**self.catalog, "source": dict(self.source)}
            support = {**self.support, "catalog_source": dict(self.source)}
            self.assertEqual(build_gap_matrix(catalog, support, ROOT)["entry_count"], 3)
            support["catalog_source"][key] = "different"
            with self.assertRaisesRegex(XedFormatError, "does not match catalog"):
                build_gap_matrix(catalog, support, ROOT)
            for source in (catalog["source"], support["catalog_source"]):
                del source[key]
            with self.assertRaisesRegex(XedFormatError, "must be non-empty text"):
                build_gap_matrix(catalog, support, ROOT)

    def test_blank_catalog_form_ids_are_rejected_even_if_unclaimed(self):
        for invalid in ("", " ", "\t\n", "\u2003"):
            with self.subTest(invalid=invalid):
                forms = [dict(form) for form in self.catalog["forms"]]
                forms[0]["id"] = invalid
                catalog = {**self.catalog, "forms": forms}
                with self.assertRaisesRegex(XedFormatError, "invalid or duplicate form ID"):
                    build_gap_matrix(catalog, self.support, ROOT)
        self.assertEqual(build_gap_matrix(self.catalog, self.support, ROOT)["entry_count"], 3)

    def test_whitespace_padded_catalog_form_ids_are_rejected(self):
        for invalid in (" b", "b ", "\tb", "b\n", "\u2003b", "b\u2003"):
            with self.subTest(invalid=invalid):
                forms = [dict(form) for form in self.catalog["forms"]]
                forms[0]["id"] = invalid
                catalog = {**self.catalog, "forms": forms}
                with self.assertRaisesRegex(XedFormatError, "invalid or duplicate form ID"):
                    build_gap_matrix(catalog, self.support, ROOT)
        self.assertEqual(build_gap_matrix(self.catalog, self.support, ROOT)["entry_count"], 3)

    def test_all_stage_state_combinations_respect_dependencies(self):
        from itertools import product

        stages = ("decode", "semantics", "translation", "verification")
        states = ("missing", "partial", "implemented_unverified", "verified", "unsupported_by_design")
        implemented = {"partial", "implemented_unverified", "verified"}
        catalog = {**self.catalog, "forms": [self.catalog["forms"][1]]}
        def claim(state):
            evidence = (["test:tests/isa/test_gap_matrix.py"] if state == "verified" else
                        ["code:tools/isa/gaps.py"] if state in implemented else [])
            result = {"state": state, "evidence": evidence}
            if state == "unsupported_by_design":
                result["rationale"] = "synthetic exclusion"
            return result

        accepted = rejected = 0
        for vector in product(states, repeat=4):
            decode, semantics, translation, verification = vector
            with self.subTest(vector=vector):
                support = {**self.support, "forms": {"a": {
                    stage: claim(state) for stage, state in zip(stages, vector)}}}
                missing_prerequisite = (translation in implemented and
                                        (decode not in implemented or semantics not in implemented))
                premature_verification = (verification == "verified" and
                                          vector[:3] != ("verified",) * 3)
                if missing_prerequisite or premature_verification:
                    reason = ("translation cannot be implemented" if missing_prerequisite else
                              "full verification requires verified")
                    with self.assertRaisesRegex(XedFormatError, reason):
                        build_gap_matrix(catalog, support, ROOT)
                    rejected += 1
                else:
                    report = build_gap_matrix(catalog, support, ROOT)
                    self.assertEqual(report["entry_count"], 1)
                    row = report["forms"][0]
                    self.assertEqual(row["id"], "a")
                    for stage, state in zip(stages, vector):
                        self.assertEqual(row["stages"][stage], claim(state))
                        expected = {name: int(name == state) for name in states}
                        self.assertEqual(report["stage_counts"][stage], expected)
                        self.assertEqual(report["families"][0]["stage_counts"][stage], expected)
                    accepted += 1
        self.assertEqual(accepted + rejected, 625)
        self.assertGreater(accepted, 0)
        self.assertGreater(rejected, 0)

    def test_schema_version_must_be_integer_one(self):
        for invalid in (True, False, 1.0, 0, 2, "1", None, [], {}):
            for target in ("catalog", "support", "both"):
                with self.subTest(invalid=invalid, target=target):
                    catalog = dict(self.catalog)
                    support = dict(self.support)
                    if target in ("catalog", "both"):
                        catalog["schema_version"] = invalid
                    if target in ("support", "both"):
                        support["schema_version"] = invalid
                    with self.assertRaisesRegex(XedFormatError, "schema version 1"):
                        build_gap_matrix(catalog, support, ROOT)
        for target in ("catalog", "support"):
            with self.subTest(absent=target):
                catalog = dict(self.catalog)
                support = dict(self.support)
                del (catalog if target == "catalog" else support)["schema_version"]
                with self.assertRaisesRegex(XedFormatError, "schema version 1"):
                    build_gap_matrix(catalog, support, ROOT)
        self.assertEqual(build_gap_matrix(self.catalog, self.support, ROOT)["entry_count"], 3)


class EvidencePathTests(unittest.TestCase):
    def test_resolution_errors_are_domain_errors(self):
        for error in (RuntimeError("Symlink loop"), OSError("I/O failure"), ValueError("bad path")):
            with self.subTest(error=type(error).__name__), patch.object(Path, "resolve", side_effect=error):
                with self.assertRaisesRegex(XedFormatError, "invalid evidence path"):
                    _validate_evidence(["test:synthetic.py"], "a.decode", Path("."))

    def test_stat_errors_are_domain_errors(self):
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            with patch.object(Path, "is_file", side_effect=OSError("I/O failure")):
                with self.assertRaisesRegex(XedFormatError, "invalid evidence path"):
                    _validate_evidence(["code:synthetic.py"], "a.decode", root)

    def test_real_invalid_and_valid_paths(self):
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            (root / "valid.py").write_text("pass\n", encoding="utf-8")
            self.assertEqual(_validate_evidence(["test:valid.py::case"], "a.decode", root),
                             ["test:valid.py::case"])
            with self.assertRaisesRegex(XedFormatError, "evidence path"):
                _validate_evidence(["test:bad\0path"], "a.decode", root)
            try:
                (root / "cycle").symlink_to("cycle")
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
            with self.assertRaisesRegex(XedFormatError, "evidence path"):
                _validate_evidence(["test:cycle"], "a.decode", root)


if __name__ == "__main__":
    unittest.main()
