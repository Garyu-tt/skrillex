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

    def test_each_stage_enforces_evidence_and_rationale_contract(self):
        stages = ("decode", "semantics", "translation", "verification")
        concrete = ["test:tests/isa/test_gap_matrix.py"]
        code = ["code:tools/isa/gaps.py"]
        invalid = [
            ({"state": "missing", "evidence": concrete}, "missing state cannot claim evidence"),
            *[({"state": state, "evidence": []}, "requires evidence")
              for state in ("partial", "implemented_unverified", "verified")],
            *[({"state": "verified", "evidence": evidence}, "verified requires test: or hardware:")
              for evidence in (code, ["command:make check"], ["external:reference"],
                               code + ["command:make check", "external:reference"])],
            ({"state": "unsupported_by_design", "evidence": []}, "requires a rationale"),
            ({"state": "unsupported_by_design", "evidence": [], "rationale": None}, "requires a rationale"),
            *[({"state": "unsupported_by_design", "evidence": [], "rationale": reason},
               "rationale must be non-empty text") for reason in ("", " \t", 7, True, [], {})],
        ]
        valid = [
            {"state": "missing", "evidence": []},
            {"state": "partial", "evidence": code},
            {"state": "implemented_unverified", "evidence": ["command:make check"]},
            {"state": "verified", "evidence": concrete},
            {"state": "verified", "evidence": ["hardware:synthetic fixture"] + code},
            {"state": "unsupported_by_design", "evidence": [], "rationale": "outside fixture scope"},
        ]
        for index, stage in enumerate(stages):
            def with_claim(target):
                claim = {key: ({"state": "verified", "evidence": concrete} if i < index
                               else {"state": "missing", "evidence": []})
                         for i, key in enumerate(stages)}
                claim[stage] = target
                return {**self.support, "forms": {"a": claim}}

            for target, diagnostic in invalid:
                with self.subTest(stage=stage, invalid=target):
                    with self.assertRaisesRegex(XedFormatError, rf"a\.{stage}.*{diagnostic}"):
                        build_gap_matrix(self.catalog, with_claim(target), ROOT)
            for target in valid:
                with self.subTest(stage=stage, valid=target):
                    report = build_gap_matrix(self.catalog, with_claim(target), ROOT)
                    row = next(row for row in report["forms"] if row["id"] == "a")
                    self.assertEqual(row["stages"][stage], target)
                    self.assertEqual(report["stage_counts"][stage][target["state"]],
                                     3 if target["state"] == "missing" else 1)
                    self.assertEqual(sum(report["stage_counts"][stage].values()), 3)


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
