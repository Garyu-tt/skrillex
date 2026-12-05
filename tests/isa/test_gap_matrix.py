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

    def test_path_errors_preserve_claim_context_and_original_cause(self):
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            relative = "evidence file.py"
            (root / relative).write_text("pass\n", encoding="utf-8")
            cases = (("resolve", RuntimeError("loop")),
                     ("resolve", OSError("resolve failure")),
                     ("resolve", ValueError("bad path")),
                     ("is_file", OSError("stat failure")),
                     ("is_file", ValueError("bad stat path")))
            for kind, stage in (("test", "decode"), ("code", "semantics")):
                where = f"fixture.form.{stage}"
                evidence = [f"{kind}:{relative}::case"]
                for method, error in cases:
                    with self.subTest(kind=kind, method=method, error=type(error).__name__):
                        with patch.object(Path, method, side_effect=error) as probe:
                            with self.assertRaises(XedFormatError) as caught:
                                _validate_evidence(evidence, where, root)
                            probe.assert_called_once()
                        self.assertEqual(str(caught.exception),
                                         f"{where}: invalid evidence path: {relative!r}")
                        self.assertIs(caught.exception.__cause__, error)
                        self.assertEqual(_validate_evidence(evidence, where, root), evidence)


if __name__ == "__main__":
    unittest.main()
