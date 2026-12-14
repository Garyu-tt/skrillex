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

    def test_operand_access_is_exact_and_keeps_qualifier_order(self):
        from tools.isa.xed_model import _parse_operand

        for slot in ('REG0', 'MEM0', 'IMM1', 'RELBR', 'AGEN', 'PTR'):
            for access in ('r', 'w', 'rw', 'rcw', 'crw', 'cw', 'rw_extra', 'RW'):
                for explicit in (False, True):
                    with self.subTest(slot=slot, access=access, explicit=explicit):
                        expression = 'EXPR' if explicit else slot
                        token = (slot + '=' if explicit else '') + expression + ':v:' + access + ':SUPP'
                        actual = _parse_operand(token)['items']
                        self.assertEqual(actual, [{
                            'slot': slot, 'expression': expression,
                            'qualifiers': ['v', access, 'SUPP'],
                            'access': access if access not in ('rw_extra', 'RW') else None,
                        }])
        self.assertIsNone(_parse_operand('REG0=rw:v:SUPP')['items'][0]['access'])

    def test_moffs_is_exact_and_local_to_each_alternative(self):
        text = ("{\nICLASS: EXAMPLE\n"
                "PATTERN: 0xA1 MEMDISPv()\n"
                "PATTERN: 0x8B MODRM()\n"
                "PATTERN: 0xA1 OTHER_MEMDISPv()\n}\n")
        form = normalize_record(parse_records(text, "offsets.txt")[0], REVISION)
        self.assertEqual([p["moffs_bits_by_address_size"] for p in form["patterns"]],
                         [{"16": 16, "32": 32, "64": 64}, None, None])
        self.assertTrue(all(p["explicit_immediate_reads"] == [] for p in form["patterns"]))

    def test_vector_selectors_are_local_to_each_pattern(self):
        patterns = ["VV1 0x58 VNP VL128 W0", "EVV 0x58 V66 VL256 W1",
                    "EVV 0x58 VF3 VL512", "VV1 0x58 VF2 VF2 W0 W0",
                    "0x58 W1suffix NOVF2 VL128suffix FIX_ROUND_LEN128()"]
        def form(lines):
            source = "{\nICLASS: EXAMPLE\n" + "".join("PATTERN: " + line + "\n" for line in lines) + "}\n"
            return normalize_record(parse_records(source, "selectors.txt")[0], REVISION)

        rows = form(patterns)["patterns"]
        self.assertEqual([(p["encoded_pp"], p["explicit_xed_vl"]) for p in rows],
                         [(0, 0), (1, 1), (2, 2), (3, None), (None, None)])
        self.assertEqual([p["explicit_xed_w"] for p in rows], [0, 1, None, 0, None])
        legacy = form(["0x98 rexw_prefix", "0x98 norexw_prefix"])["patterns"]
        self.assertEqual([p["explicit_xed_w"] for p in legacy], [1, 0])
        aliases = "VMAP0 V0F V0F38 V0F3A MAP4 MAP5 MAP6 MAP7 XMAP8 XMAP9 XMAPA".split()
        map_rows = form([f"{token} {token}" for token in aliases] +
                        ["0x0F 0x38", "XMAPA_extra"])["patterns"]
        self.assertEqual([p["explicit_xed_map"] for p in map_rows], [*range(11), None, None])
        for pattern in ("XMAP9 XMAPA", "VF2 VF3", "VL128 VL512", "W0 W1", "W1 norexw_prefix"):
            with self.subTest(pattern=pattern), self.assertRaisesRegex(XedFormatError, "conflicting"):
                form([pattern])

    def test_immediate_layouts_follow_each_pattern_in_wire_order(self):
        patterns = ["UIMM16() UIMM8_1()", "UIMMv()", "SIMMz()", "ONE() UIMM8_extra()",
                    "UIMM32()", "SIMM8()", "SE_IMM8()", "UIMM8()"]
        source = "{\nICLASS: EXAMPLE\n" + "".join("PATTERN: " + p + "\n" for p in patterns) + "}\n"
        form = normalize_record(parse_records(source, "immediates.txt")[0], REVISION)
        layouts = [[(r["rule"], r["slot"], tuple(r["bits_by_operand_size"][k] for k in ("16","32","64")))
                    for r in p["explicit_immediate_reads"]] for p in form["patterns"]]
        self.assertEqual(layouts, [
            [("UIMM16()", 0, (16,16,16)), ("UIMM8_1()", 1, (8,8,8))],
            [("UIMMv()", 0, (16,32,64))], [("SIMMz()", 0, (16,32,32))], [],
            [("UIMM32()", 0, (32,32,32))], [("SIMM8()", 0, (8,8,8))],
            [("SE_IMM8()", 0, (8,8,8))], [("UIMM8()", 0, (8,8,8))],
        ])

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
