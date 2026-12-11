# SPDX-License-Identifier: GPL-3.0-or-later
from __future__ import annotations

import copy
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest


REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.coverage import render_summary, validate_support
from tools.isa.xed_model import (
    XedFormatError,
    build_catalog,
    canonical_json_bytes,
    normalize_record,
    parse_records,
)


FIXTURE = Path(__file__).parent / "fixtures" / "xed-mini.xed.txt"
REVISION = "65b44abb914477fa25fbe78f0dcc6abd4d6586f1"
SOURCE = {
    "name": "intel-xed",
    "url": "https://github.com/intelxed/xed",
    "revision": REVISION,
    "license": "Apache-2.0",
    "default_scope": "base",
}


def empty_support() -> dict[str, object]:
    return {
        "schema_version": 1,
        "architecture": "x86",
        "catalog_source": {"name": "intel-xed", "revision": REVISION},
        "forms": {},
        "notes": [],
    }


def missing_stage() -> dict[str, object]:
    return {"state": "missing", "evidence": []}


class XedParserTests(unittest.TestCase):
    def setUp(self) -> None:
        self.text = FIXTURE.read_text(encoding="utf-8")
        self.records = parse_records(self.text, "datafiles/xed-mini.xed.txt")

    def test_continuations_flags_and_operands_are_structured(self) -> None:
        self.assertEqual(len(self.records), 3)
        add = normalize_record(self.records[0], REVISION)
        assert add is not None
        self.assertEqual(add["iclass"], "ADD")
        self.assertEqual(add["iforms"], ["ADD_MEMb_IMMb_80r0"])
        self.assertEqual(add["patterns"][0]["literal_bytes"], ["0X80"])
        self.assertIn("nolock_prefix", add["patterns"][0]["prefix_rules"])
        self.assertEqual(len(add["operands"][0]["items"]), 2)
        self.assertEqual(add["operands"][0]["items"][0]["access"], "rw")
        self.assertEqual(add["flags"][0]["actions"][0], {"name": "OF", "action": "mod"})

    def test_repeated_fields_are_preserved(self) -> None:
        form = normalize_record(self.records[1], REVISION)
        assert form is not None
        self.assertEqual(len(form["patterns"]), 2)
        self.assertEqual(len(form["operands"]), 2)
        self.assertEqual(form["patterns"][1]["literal_bytes"], ["0X0F", "0X09"])

    def test_mode_and_size_constraints_stay_with_their_encoding_alternative(self):
        records = parse_records(
            "{\nICLASS: BRANCH\nPATTERN: 0xE3 mode16 eamode16 eosz16\n"
            "PATTERN: 0xE3 mode32 eamode32 not_eosz16\n"
            "PATTERN: 0xE3 mode64 eamode64 EOSZ!=3\n}\n", "modes.txt"
        )
        form = normalize_record(records[0], REVISION)
        self.assertEqual([p["constraints"] for p in form["patterns"]], [
            ["mode16", "eamode16", "eosz16"],
            ["mode32", "eamode32", "not_eosz16"],
            ["mode64", "eamode64", "EOSZ!=3"],
        ])

    def test_modrm_domains_against_all_bytes_per_alternative(self):
        patterns = [
            ("MOD[mm] MOD!=3 REG[1-7] RM[nnn]", lambda m, g, r: m < 3 and g != 0),
            ("MOD[0b11] MOD=3 REG[0b101] RM[0b100]", lambda m, g, r: (m,g,r) == (3,5,4)),
            ("MOD[mm] MOD=0 REG[rrr] RM[nnn] RM!=5", lambda m, g, r: m == 0 and r != 5),
        ]
        source = "{\nICLASS: MATRIX\n" + "".join("PATTERN: 0x00 " + p + "\n" for p, _ in patterns) + "}\n"
        form = normalize_record(parse_records(source, "matrix.txt")[0], REVISION)
        for alternative, (_, expected) in zip(form["patterns"], patterns, strict=True):
            domains = alternative["modrm_domains"]
            for byte in range(256):
                mod, reg, rm = byte >> 6, (byte >> 3) & 7, byte & 7
                self.assertEqual(mod in domains["MOD"] and reg in domains["REG"] and
                                 rm in domains["RM"], expected(mod, reg, rm))
        self.assertIsNone(normalize_record(self.records[1], REVISION)["patterns"][0]["modrm_domains"])

    def test_missing_iform_is_explicit(self) -> None:
        form = normalize_record(self.records[2], REVISION)
        assert form is not None
        self.assertEqual(form["iforms"], [])
        self.assertEqual(form["patterns"][0]["constraints"], ["not64"])

    def test_stable_id_ignores_path_and_line_movement(self) -> None:
        shifted = parse_records("\n\n\n" + self.text, "elsewhere/copied.xed.txt")
        original_ids = [normalize_record(record, REVISION)["id"] for record in self.records]
        shifted_ids = [normalize_record(record, REVISION)["id"] for record in shifted]
        self.assertEqual(original_ids, shifted_ids)

    def test_stable_id_uses_encoding_identity_not_classification_metadata(self) -> None:
        reclassified = self.text.replace("EXTENSION: BASE", "EXTENSION: FUTURE")
        changed = parse_records(reclassified, "datafiles/xed-mini.xed.txt")
        original_ids = [normalize_record(record, REVISION)["id"] for record in self.records]
        changed_ids = [normalize_record(record, REVISION)["id"] for record in changed]
        self.assertEqual(original_ids, changed_ids)

    def test_unterminated_record_fails(self) -> None:
        with self.assertRaisesRegex(XedFormatError, "unterminated record"):
            parse_records("{\nICLASS: BAD\n", "bad.xed.txt")


class CatalogAndCoverageTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.xed_root = Path(self.temp.name) / "xed"
        datafiles = self.xed_root / "datafiles"
        datafiles.mkdir(parents=True)
        shutil.copyfile(FIXTURE, datafiles / "xed-mini.xed.txt")
        (datafiles / "files.cfg").write_text(
            "dec-instructions : xed-mini.xed.txt\n", encoding="utf-8"
        )
        self.catalog = build_catalog(self.xed_root, SOURCE, "base")

    def test_catalog_is_deterministic_and_compact_stats_are_exact(self) -> None:
        again = build_catalog(self.xed_root, SOURCE, "base")
        self.assertEqual(canonical_json_bytes(self.catalog), canonical_json_bytes(again))
        statistics = self.catalog["statistics"]
        self.assertEqual(statistics["catalogued_forms"], 3)
        self.assertEqual(statistics["unique_iclasses"], 3)
        self.assertEqual(statistics["forms_without_iform"], 2)
        self.assertEqual(statistics["forms_with_repeated_patterns"], 1)

    def test_empty_overlay_makes_no_implicit_support_claims(self) -> None:
        counts = validate_support(self.catalog, empty_support(), REPO_ROOT)
        for stage in counts.values():
            self.assertEqual(stage["missing"], 3)
            self.assertEqual(stage["verified"], 0)
        rendered = render_summary(self.catalog, empty_support(), counts)
        self.assertIn("| Decode | 3 | 0 | 0 | 0 | 0 |", rendered)
        self.assertIn("Cataloguing an XED entry does not prove", rendered)

    def test_schema_versions_require_exact_integers(self) -> None:
        values = [1, True, False, 1.0, 0, 2, "1", None, [], {}]
        for catalog_version in values:
            for support_version in values:
                with self.subTest(catalog=catalog_version, support=support_version):
                    catalog = {**self.catalog, "schema_version": catalog_version}
                    support = {**empty_support(), "schema_version": support_version}
                    if (type(catalog_version) is int and catalog_version == 1
                            and type(support_version) is int and support_version == 1):
                        counts = validate_support(catalog, support, REPO_ROOT)
                        self.assertEqual(counts["decode"]["missing"], 3)
                        self.assertEqual(counts["decode"]["verified"], 0)
                    else:
                        with self.assertRaisesRegex(XedFormatError, "schema version 1"):
                            validate_support(catalog, support, REPO_ROOT)

    def test_empty_evidence_detail_does_not_qualify_coverage(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        claim = {stage: missing_stage() for stage in
                 ("decode", "semantics", "translation", "verification")}
        support["forms"] = {form_id: claim}
        for kind in ("hardware", "command", "external", "test", "code"):
            for suffix in ("", " \t", "\u2003"):
                with self.subTest(kind=kind, suffix=suffix):
                    claim["decode"] = {"state": "verified", "evidence": [kind + ":" + suffix]}
                    with self.assertRaisesRegex(XedFormatError, "evidence detail must be non-empty"):
                        validate_support(self.catalog, support, REPO_ROOT)
        for evidence in ("hardware:synthetic fixture", "command:make test",
                         "external:synthetic reference", "test:tests/isa/test_xed_import.py",
                         "code:tools/isa/coverage.py"):
            with self.subTest(evidence=evidence):
                claim["decode"] = {"state": "partial", "evidence": [evidence]}
                counts = validate_support(self.catalog, support, REPO_ROOT)
                self.assertEqual(counts["decode"]["partial"], 1)
                self.assertEqual(counts["decode"]["verified"], 0)

    def test_catalog_and_overlay_require_nonblank_source_provenance(self) -> None:
        missing = object()
        for key in ("name", "revision"):
            for invalid in (None, "", " \t", "\u2003", 123, True, [], {}, missing):
                for target in ("both", "catalog", "support"):
                    with self.subTest(key=key, invalid=invalid, target=target):
                        catalog = {**self.catalog, "source": dict(self.catalog["source"])}
                        support = empty_support()
                        for name, source in (("catalog", catalog["source"]),
                                             ("support", support["catalog_source"])):
                            if target in ("both", name):
                                if invalid is missing:
                                    del source[key]
                                else:
                                    source[key] = invalid
                        with self.assertRaisesRegex(XedFormatError, "must be non-empty text"):
                            validate_support(catalog, support, REPO_ROOT)
            support = empty_support()
            counts = validate_support(self.catalog, support, REPO_ROOT)
            self.assertEqual(counts["decode"]["missing"], 3)
            support["catalog_source"][key] = "different"
            with self.assertRaisesRegex(XedFormatError, "does not match catalog"):
                validate_support(self.catalog, support, REPO_ROOT)

    def test_unknown_form_claim_is_rejected(self) -> None:
        support = empty_support()
        support["forms"] = {"xed:does-not-exist": {}}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_translation_without_decode_and_semantics_is_rejected(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": missing_stage(),
                "semantics": missing_stage(),
                "translation": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "translation cannot be implemented"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_full_verification_cannot_skip_translation(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "semantics": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "translation": missing_stage(),
                "verification": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
            }
        }
        with self.assertRaisesRegex(XedFormatError, "full verification requires"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_exact_decode_claim_with_real_evidence_is_accepted(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_xed_import.py::fixture"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
                "comment": "Parser-only evidence; no semantic claim.",
            }
        }
        counts = validate_support(self.catalog, support, REPO_ROOT)
        self.assertEqual(counts["decode"]["verified"], 1)
        self.assertEqual(counts["semantics"]["missing"], 3)

    def test_missing_evidence_path_is_rejected(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/not-present.py::fixture"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "evidence path does not exist"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_evidence_path_cannot_escape_repository(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        outside = self.xed_root.parent / "outside.txt"
        outside.write_text("not repository evidence", encoding="utf-8")
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "partial",
                    "evidence": ["code:../outside.txt"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "escapes the repository"):
            validate_support(self.catalog, support, self.xed_root)

    def test_command_alone_cannot_mark_a_stage_verified(self) -> None:
        form_id = self.catalog["forms"][0]["id"]
        support = empty_support()
        support["forms"] = {
            form_id: {
                "decode": {
                    "state": "verified",
                    "evidence": ["command:python decoder_smoke.py"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(XedFormatError, "requires test: or hardware:"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_unknown_overlay_field_is_rejected(self) -> None:
        support = empty_support()
        support["auto_promote_iclass"] = True
        with self.assertRaisesRegex(XedFormatError, "unexpected fields"):
            validate_support(self.catalog, support, REPO_ROOT)


if __name__ == "__main__":
    unittest.main()
