# SPDX-License-Identifier: GPL-3.0-or-later
from __future__ import annotations

import copy
from contextlib import redirect_stdout, redirect_stderr
import io
import os
import hashlib
from pathlib import Path
import shutil
import sys
import tempfile
import unittest


REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.spirv_coverage import main as coverage_main, render_summary, validate_support
from tools.isa.spirv_model import (
    SpirvFormatError,
    build_catalog,
    canonical_json_bytes,
    normalize_grammar,
    parse_json_bytes,
)


FIXTURE = Path(__file__).parent / "fixtures" / "spirv-core-mini.json"
REVISION = "0123456789abcdef0123456789abcdef01234567"


def source_for(data: bytes) -> dict[str, object]:
    return {
        "name": "khronos-spirv-headers",
        "url": "https://github.com/KhronosGroup/SPIRV-Headers",
        "revision": REVISION,
        "license": "MIT",
        "grammar_path": "include/spirv/unified1/spirv.core.grammar.json",
        "grammar_sha256": hashlib.sha256(data).hexdigest(),
    }


def empty_support(digest: str) -> dict[str, object]:
    return {
        "schema_version": 1,
        "architecture": "spirv",
        "catalog_source": {
            "name": "khronos-spirv-headers",
            "revision": REVISION,
            "grammar_sha256": digest,
        },
        "forms": {},
        "notes": [],
    }


def missing_stage() -> dict[str, object]:
    return {"state": "missing", "evidence": []}


class SpirvGrammarTests(unittest.TestCase):
    def setUp(self) -> None:
        self.data = FIXTURE.read_bytes()
        self.source = source_for(self.data)
        self.raw = parse_json_bytes(self.data, str(FIXTURE))
        self.catalog = normalize_grammar(
            self.raw,
            self.source,
            str(self.source["grammar_sha256"]),
        )

    def test_inventory_preserves_descriptors_versions_and_provenance(self) -> None:
        statistics = self.catalog["statistics"]
        self.assertEqual(statistics["instructions"], 2)
        self.assertEqual(statistics["instruction_alias_names"], 1)
        self.assertEqual(statistics["operand_kinds"], 7)
        self.assertEqual(statistics["enumerants"], 3)
        self.assertEqual(statistics["enumerant_alias_names"], 1)
        instruction = next(
            item for item in self.catalog["instructions"] if item["opname"] == "OpSyntheticAdd"
        )
        self.assertEqual(instruction["id"], "spirv:opcode:5")
        self.assertEqual(instruction["operands"][-1]["quantifier"], "?")
        self.assertEqual(instruction["capabilities"], ["Shader"])
        self.assertEqual(instruction["extensions"], ["SPV_TEST_synthetic"])
        self.assertEqual(instruction["last_version"], "1.6")
        self.assertEqual(instruction["provenance"]["json_pointer"], "/instructions/1")

    def test_instruction_alias_resolves_to_one_opcode_record(self) -> None:
        canonical = self.catalog["instruction_name_index"]["OpSyntheticAdd"]
        alias = self.catalog["instruction_name_index"]["OpSyntheticAddKHR"]
        self.assertEqual(canonical, alias)
        self.assertEqual(alias["id"], "spirv:opcode:5")
        self.assertEqual(len(self.catalog["instructions"]), 2)

    def test_enumerant_alias_resolves_to_one_numeric_record(self) -> None:
        canonical = self.catalog["enumerant_name_index"]["MemoryAccess.Volatile"]
        alias = self.catalog["enumerant_name_index"]["MemoryAccess.VolatileKHR"]
        self.assertEqual(canonical, alias)
        self.assertEqual(alias["numeric_value"], 1)

    def test_composite_base_repetition_is_preserved(self) -> None:
        pair = next(
            item for item in self.catalog["operand_kinds"] if item["kind"] == "PairIdRefIdRef"
        )
        self.assertEqual(pair["bases"], ["IdRef", "IdRef"])

    def test_duplicate_opcode_is_rejected(self) -> None:
        raw = copy.deepcopy(self.raw)
        duplicate = copy.deepcopy(raw["instructions"][1])
        duplicate["opname"] = "OpOtherName"
        duplicate["aliases"] = []
        raw["instructions"].append(duplicate)
        with self.assertRaisesRegex(SpirvFormatError, "duplicate opcode 5"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_instruction_alias_cannot_shadow_canonical_name(self) -> None:
        raw = copy.deepcopy(self.raw)
        raw["instructions"][1]["aliases"] = ["OpNop"]
        with self.assertRaisesRegex(SpirvFormatError, "collides"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_enumerant_alias_cannot_shadow_name_in_same_kind(self) -> None:
        raw = copy.deepcopy(self.raw)
        memory = next(item for item in raw["operand_kinds"] if item["kind"] == "MemoryAccess")
        memory["enumerants"][1]["aliases"] = ["None"]
        with self.assertRaisesRegex(SpirvFormatError, "collides"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_unknown_operand_kind_is_rejected(self) -> None:
        raw = copy.deepcopy(self.raw)
        raw["instructions"][1]["operands"][0]["kind"] = "NotARealKind"
        with self.assertRaisesRegex(SpirvFormatError, "unknown operand kind"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_semantics_field_is_not_accepted_from_grammar(self) -> None:
        raw = copy.deepcopy(self.raw)
        raw["instructions"][1]["semantics"] = "add the operands"
        with self.assertRaisesRegex(SpirvFormatError, "unexpected fields: semantics"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_duplicate_json_keys_and_nan_are_rejected(self) -> None:
        with self.assertRaisesRegex(SpirvFormatError, "duplicate JSON object key"):
            parse_json_bytes(b'{"x": 1, "x": 2}', "duplicate.json")
        with self.assertRaisesRegex(SpirvFormatError, "non-standard JSON constant"):
            parse_json_bytes(b'{"x": NaN}', "nan.json")


class SpirvCatalogAndCoverageTests(unittest.TestCase):
    def setUp(self) -> None:
        self.data = FIXTURE.read_bytes()
        self.source = source_for(self.data)
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "headers"
        grammar = self.root / "include" / "spirv" / "unified1" / "spirv.core.grammar.json"
        grammar.parent.mkdir(parents=True)
        shutil.copyfile(FIXTURE, grammar)
        self.catalog = build_catalog(self.root, self.source)


    def test_coverage_cli_refuses_input_aliases_and_preserves_check(self) -> None:
        root = Path(self.temp.name) / "coverage-files"
        root.mkdir()
        catalog = root / "catalog.json"
        support = root / "support.json"
        overlay = empty_support(str(self.source["grammar_sha256"]))
        catalog.write_bytes(canonical_json_bytes(self.catalog))
        support.write_bytes(canonical_json_bytes(overlay))
        original = {p: p.read_bytes() for p in (catalog, support)}
        args = ["--catalog", str(catalog), "--support", str(support),
                "--repo-root", str(REPO_ROOT)]

        def run(flag, target):
            stderr = io.StringIO()
            with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                result = coverage_main(args + [flag, str(target)])
            return result, stderr.getvalue()

        for source in original:
            kinds = ["direct", "hardlink", "symlink", "symlink-parent"] if os.name != "nt" else ["direct"]
            for kind in kinds:
                with self.subTest(source=source.name, kind=kind):
                    link = root / "alias"
                    if kind == "direct":
                        alias = source
                    elif kind == "hardlink":
                        os.link(source, link)
                        alias = link
                    elif kind == "symlink":
                        link.symlink_to(source)
                        alias = link
                    else:
                        link.symlink_to(root, target_is_directory=True)
                        alias = link / source.name
                    try:
                        result, error = run("--output", alias)
                        self.assertEqual(result, 2)
                        self.assertIn("output must not alias", error)
                        self.assertTrue(alias.samefile(source))
                        for path, data in original.items():
                            self.assertEqual(path.read_bytes(), data)
                        result, error = run("--check", alias)
                        self.assertEqual(result, 2)
                        self.assertIn("coverage summary is stale", error)
                        for path, data in original.items():
                            self.assertEqual(path.read_bytes(), data)
                    finally:
                        if kind != "direct":
                            link.unlink()

        blocked = root / "directory"
        blocked.mkdir()
        self.assertEqual(run("--output", blocked)[0], 2)
        self.assertTrue(blocked.is_dir())
        output = root / "new" / "report.md"
        expected = render_summary(self.catalog, overlay,
                                  validate_support(self.catalog, overlay, REPO_ROOT)).encode("utf-8")
        for _ in range(2):
            self.assertEqual(run("--output", output)[0], 0)
            self.assertEqual(output.read_bytes(), expected)
            self.assertEqual(run("--check", output)[0], 0)
        for path, data in original.items():
            self.assertEqual(path.read_bytes(), data)

    def test_catalog_generation_is_byte_deterministic(self) -> None:
        again = build_catalog(self.root, self.source)
        self.assertEqual(canonical_json_bytes(self.catalog), canonical_json_bytes(again))

    def test_pinned_grammar_digest_is_enforced(self) -> None:
        source = dict(self.source)
        source["grammar_sha256"] = "0" * 64
        with self.assertRaisesRegex(SpirvFormatError, "SHA-256 mismatch"):
            build_catalog(self.root, source)

    def test_empty_overlay_does_not_infer_shader_semantics(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        for stage in counts.values():
            self.assertEqual(stage["missing"], 2)
            self.assertEqual(stage["verified"], 0)
        summary = render_summary(self.catalog, support, counts)
        self.assertIn("does not imply shader validation", summary)
        self.assertIn("| Semantics | 2 | 0 | 0 | 0 | 0 |", summary)

    def test_unknown_opcode_claim_is_rejected(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        support["forms"] = {"spirv:opcode:999": {}}
        with self.assertRaisesRegex(SpirvFormatError, "unknown instruction IDs"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_validation_without_decode_is_rejected(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        support["forms"] = {
            "spirv:opcode:5": {
                "decode": missing_stage(),
                "validation": {
                    "state": "partial",
                    "evidence": ["code:tools/isa/spirv_model.py::normalize_grammar"],
                },
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(SpirvFormatError, "validation cannot be implemented"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_exact_decode_claim_with_test_evidence_is_accepted(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        support["forms"] = {
            "spirv:opcode:5": {
                "decode": {
                    "state": "verified",
                    "evidence": ["test:tests/isa/test_spirv_import.py::synthetic_fixture"],
                },
                "validation": missing_stage(),
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
                "comment": "Syntax-only evidence; no shader semantic claim.",
            }
        }
        counts = validate_support(self.catalog, support, REPO_ROOT)
        self.assertEqual(counts["decode"]["verified"], 1)
        self.assertEqual(counts["semantics"]["missing"], 2)

    def test_evidence_path_cannot_escape_repository(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        support["forms"] = {
            "spirv:opcode:5": {
                "decode": {
                    "state": "partial",
                    "evidence": ["code:../outside-repository.txt"],
                },
                "validation": missing_stage(),
                "semantics": missing_stage(),
                "translation": missing_stage(),
                "verification": missing_stage(),
            }
        }
        with self.assertRaisesRegex(SpirvFormatError, "escapes the repository"):
            validate_support(self.catalog, support, REPO_ROOT)


if __name__ == "__main__":
    unittest.main()
