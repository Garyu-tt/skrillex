# SPDX-License-Identifier: GPL-3.0-or-later
from __future__ import annotations

import copy
import hashlib
from pathlib import Path
import shutil
import sys
import tempfile
import unittest


REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.spirv_coverage import render_summary, validate_support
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


    def test_summary_rejects_missing_inventory_fields(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for key in (
            "instructions", "instruction_alias_names", "operand_descriptors",
            "operand_kinds", "enumerants", "enumerant_alias_names",
            "provisional_instructions", "distinct_instruction_capabilities",
            "distinct_instruction_extensions", "instruction_classes", "instruction_versions",
        ):
            with self.subTest(key=key):
                catalog = copy.deepcopy(self.catalog)
                del catalog["statistics"][key]
                with self.assertRaises(SpirvFormatError) as caught:
                    render_summary(catalog, support, counts)
                self.assertIn(f"statistics.{key}", str(caught.exception))
                self.assertEqual(render_summary(self.catalog, support, counts), expected)
        catalog = copy.deepcopy(self.catalog)
        del catalog["statistics"]
        with self.assertRaisesRegex(SpirvFormatError, "catalog.statistics"):
            render_summary(catalog, support, counts)
        self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_summary_rejects_stage_counts_not_matching_support_forms(self) -> None:
        for has_claim in (False, True):
            support = empty_support(str(self.source["grammar_sha256"]))
            if has_claim:
                support["forms"] = {"spirv:opcode:5": {
                    **{stage: missing_stage() for stage in
                       ("validation", "semantics", "translation", "verification")},
                    "decode": {"state": "verified",
                               "evidence": ["test:tests/isa/test_spirv_import.py::synthetic_fixture"]},
                }}
            counts = validate_support(self.catalog, support, REPO_ROOT)
            expected = render_summary(self.catalog, support, counts)
            for stage in counts:
                for state in ("partial", "implemented_unverified", "verified", "unsupported_by_design"):
                    with self.subTest(has_claim=has_claim, stage=stage, state=state):
                        forged = copy.deepcopy(counts)
                        forged[stage]["missing"] -= 1
                        forged[stage][state] += 1
                        self.assertEqual(sum(forged[stage].values()), sum(counts[stage].values()))
                        with self.assertRaisesRegex(SpirvFormatError, f"coverage {stage} counts must match support forms"):
                            render_summary(self.catalog, support, forged)
                        self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_summary_rejects_malformed_stage_count_rows(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        total = self.catalog["statistics"]["instructions"]
        for stage in counts:
            for row in (
                {"missing": total + 1, "verified": -1},
                {"missing": total - 1, "verified": True},
                {"missing": total - 1, "verified": 1.0},
                {"missing": total - 1, "unknown": 1},
                {"missing": total, "unknown": 0},
                {"missing": total, "verified": "0"},
                [],
            ):
                with self.subTest(stage=stage, row=row):
                    forged = copy.deepcopy(counts)
                    forged[stage] = type(counts[stage])(row) if isinstance(row, dict) else row
                    with self.assertRaises(SpirvFormatError) as caught:
                        render_summary(self.catalog, support, forged)
                    self.assertIn(f"coverage {stage}", str(caught.exception))
                    self.assertEqual(render_summary(self.catalog, support, counts), expected)
        for mutation in ("missing", "extra"):
            with self.subTest(mutation=mutation):
                forged = copy.deepcopy(counts)
                if mutation == "missing":
                    del forged["decode"]
                else:
                    forged["invented"] = {"missing": total}
                with self.assertRaisesRegex(SpirvFormatError, "exactly the implementation stages"):
                    render_summary(self.catalog, support, forged)
                self.assertEqual(render_summary(self.catalog, support, counts), expected)
        self.assertEqual(render_summary(self.catalog, support,
                                        {stage: dict(row) for stage, row in counts.items()}),
                         expected)

    def test_summary_rejects_malformed_distribution_record_labels(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for key, field in (("class", "instruction_classes"), ("version", "instruction_versions")):
            for mutation in ("missing", "null", "integer", "bool", "list", "object", "empty", "bad-version"):
                if key == "class" and mutation == "bad-version":
                    continue
                with self.subTest(key=key, mutation=mutation):
                    catalog = copy.deepcopy(self.catalog)
                    item = catalog["instructions"][0]
                    if mutation == "missing":
                        del item[key]
                    else:
                        item[key] = {"null": None, "integer": 1, "bool": False,
                                     "list": [], "object": {}, "empty": "",
                                     "bad-version": "bad-version"}[mutation]
                        distribution = {}
                        for record in catalog["instructions"]:
                            label = str(record[key])
                            distribution[label] = distribution.get(label, 0) + 1
                        catalog["statistics"][field] = distribution
                    with self.assertRaises(SpirvFormatError) as caught:
                        render_summary(catalog, support, counts)
                    self.assertIn(f"catalog.instructions[0].{key}", str(caught.exception))
                    self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_summary_rejects_inconsistent_distribution_identity(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for field in ("instruction_classes", "instruction_versions"):
            for mutation in ("rename", "move", "zero"):
                with self.subTest(field=field, mutation=mutation):
                    catalog = copy.deepcopy(self.catalog)
                    distribution = catalog["statistics"][field]
                    key = next(key for key, value in distribution.items() if value > 0)
                    fake = "__synthetic_unknown__"
                    self.assertNotIn(fake, distribution)
                    if mutation == "rename":
                        distribution[fake] = distribution.pop(key)
                    elif mutation == "move":
                        distribution[key] -= 1
                        distribution[fake] = 1
                    else:
                        distribution[fake] = 0
                    self.assertEqual(sum(distribution.values()), catalog["statistics"]["instructions"])
                    with self.assertRaises(SpirvFormatError) as caught:
                        render_summary(catalog, support, counts)
                    self.assertEqual(str(caught.exception),
                                     f"statistics.{field} must match catalog instructions")
                    self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_summary_rejects_inconsistent_inventory_totals(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for field in ("instruction_classes", "instruction_versions"):
            for delta in (-1, 1):
                with self.subTest(field=field, delta=delta):
                    catalog = copy.deepcopy(self.catalog)
                    distribution = catalog["statistics"][field]
                    key = next(key for key, value in distribution.items() if value > 0)
                    distribution[key] += delta
                    with self.assertRaises(SpirvFormatError) as caught:
                        render_summary(catalog, support, counts)
                    self.assertEqual(str(caught.exception),
                                     f"statistics.{field} total must match statistics.instructions")
                    self.assertEqual(render_summary(self.catalog, support, counts), expected)
        catalog = copy.deepcopy(self.catalog)
        catalog["statistics"]["instructions"] += 1
        for field in ("instruction_classes", "instruction_versions"):
            distribution = catalog["statistics"][field]
            distribution[next(iter(distribution))] += 1
        with self.assertRaises(SpirvFormatError) as caught:
            render_summary(catalog, support, counts)
        self.assertEqual(str(caught.exception),
                         "coverage decode total must match statistics.instructions")
        self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_summary_rejects_noncanonical_inventory_counts(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for field in (
            "instructions", "instruction_alias_names", "operand_descriptors",
            "operand_kinds", "enumerants", "enumerant_alias_names",
            "provisional_instructions", "distinct_instruction_capabilities",
            "distinct_instruction_extensions",
        ):
            for value in (True, False, "1", 1.0, 1.5, -1, None, [], {}):
                with self.subTest(field=field, value=value):
                    catalog = copy.deepcopy(self.catalog)
                    catalog["statistics"][field] = value
                    with self.assertRaises(SpirvFormatError) as caught:
                        render_summary(catalog, support, counts)
                    self.assertEqual(str(caught.exception),
                                     f"statistics.{field} counts must be non-negative integers")
                    self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_summary_rejects_noncanonical_distribution_counts(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        counts = validate_support(self.catalog, support, REPO_ROOT)
        expected = render_summary(self.catalog, support, counts)
        for field in ("instruction_classes", "instruction_versions"):
            key = next(iter(self.catalog["statistics"][field]))
            for value in (True, False, "1", 1.0, 1.5, -1, None, [], {}):
                with self.subTest(field=field, value=value):
                    catalog = copy.deepcopy(self.catalog)
                    catalog["statistics"][field][key] = value
                    with self.assertRaises(SpirvFormatError) as caught:
                        render_summary(catalog, support, counts)
                    self.assertEqual(str(caught.exception),
                                     f"statistics.{field} counts must be non-negative integers")
                    self.assertEqual(render_summary(self.catalog, support, counts), expected)

    def test_duplicate_opcode_diagnostic_bounds_both_names(self) -> None:
        values = ["Ordinary", "日本語", "x\nline", "\u202e", "\x00"]
        values.extend(char * size for char in ("a", "\n", "\U000e0001", "😀")
                      for size in (63, 64, 65, 200))
        for value in values:
            prefix = value[:64]
            rendered = prefix if prefix.isprintable() else repr(prefix)
            if len(value) > 64:
                rendered += f"... ({len(value)} characters)"
            for first, second, expected in (
                (value, "OpSyntheticAdd", f"{rendered} and OpSyntheticAdd"),
                ("OpNop", value, f"OpNop and {rendered}"),
                (value, value, f"{rendered} and {rendered}"),
            ):
                raw = copy.deepcopy(self.raw)
                raw["instructions"][0]["opcode"] = 5
                raw["instructions"][0]["opname"] = first
                raw["instructions"][1]["opname"] = second
                with self.subTest(first=repr(first), second=repr(second)):
                    with self.assertRaises(SpirvFormatError) as caught:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(caught.exception)
                    self.assertEqual(message, "duplicate opcode 5: " + expected)
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

    def test_duplicate_kind_and_printing_class_diagnostics_are_bounded(self) -> None:
        values = ["Ordinary", "日本語", "x\nline", "\u202e", "\x00"]
        values.extend(char * size for char in ("a", "\n", "\U000e0001", "😀") for size in (63, 64, 65, 200))
        for value in values:
            prefix = value[:64]
            rendered = prefix if prefix.isprintable() else repr(prefix)
            if len(value) > 64:
                rendered += f"... ({len(value)} characters)"
            for target in ("duplicate-kind", "duplicate-value", "duplicate-class", "unknown-class", "unknown-opname"):
                raw = copy.deepcopy(self.raw)
                if target == "duplicate-kind":
                    item = {"category": "Id", "kind": value}
                    raw["operand_kinds"].extend([item, copy.deepcopy(item)])
                    expected = f"duplicate operand kind: {rendered}"
                elif target == "duplicate-value":
                    raw["operand_kinds"].append({
                        "category": "ValueEnum", "kind": value,
                        "enumerants": [{"enumerant": "First", "value": 1},
                                       {"enumerant": "Second", "value": 1}],
                    })
                    expected = f"operand kind {rendered} has duplicate numeric value 1; use aliases"
                elif target == "duplicate-class":
                    index = len(raw["instruction_printing_class"])
                    raw["instruction_printing_class"].extend([{"tag": value}, {"tag": value}])
                    expected = f"instruction_printing_class[{index + 1}]: duplicate printing-class tag {rendered}"
                else:
                    instruction = raw["instructions"][1]
                    if target == "unknown-class":
                        instruction["class"] = value
                        expected = f"{instruction['opname']}: unknown printing class {rendered}"
                    else:
                        instruction["opname"] = value
                        instruction["class"] = "Missing"
                        expected = f"{rendered}: unknown printing class Missing"
                with self.subTest(target=target, value=repr(value)):
                    with self.assertRaises(SpirvFormatError) as caught:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(caught.exception)
                    self.assertEqual(message, expected)
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

    def test_unknown_capability_diagnostics_are_bounded(self) -> None:
        for target in ("instruction", "enumerant"):
            for names in (["z", "a", "Shader"], ["Shader", "x\nline", "\u202e", "日本語"]):
                raw = copy.deepcopy(self.raw)
                if target == "instruction":
                    item = raw["instructions"][1]
                    item["opname"] = "Op\nBad"
                    where = item["opname"] + ".capabilities"
                else:
                    kind = next(value for value in raw["operand_kinds"] if value["kind"] == "MemoryAccess")
                    item = kind["enumerants"][1]
                    item["enumerant"] = "Volatile\u202e"
                    where = kind["kind"] + "." + item["enumerant"] + ".capabilities"
                item["capabilities"] = names
                expected = ", ".join(name if name.isprintable() else repr(name) for name in sorted(set(names) - {"Shader"}))
                with self.subTest(target=target, names=names), self.assertRaises(SpirvFormatError) as error:
                    normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                self.assertEqual(str(error.exception), f"{where!r}: unknown capabilities: {expected}")
                self.assertTrue(str(error.exception).isprintable())
                item["capabilities"] = ["Shader"]
                normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

            for reverse in (False, True):
                raw = copy.deepcopy(self.raw)
                if target == "instruction":
                    item = raw["instructions"][1]
                    item["opname"] = "Op" + "\n" * 200
                else:
                    kind = next(value for value in raw["operand_kinds"] if value["kind"] == "MemoryAccess")
                    item = kind["enumerants"][1]
                    item["enumerant"] = "Volatile" + "\n" * 200
                names = ["z" + str(i) for i in range(12)] + ["a" + "\n" * 200, "Shader"]
                item["capabilities"] = list(reversed(names)) if reverse else names
                with self.subTest(target=target, reverse=reverse), self.assertRaises(SpirvFormatError) as error:
                    normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                message = str(error.exception)
                self.assertTrue(message.isprintable())
                self.assertLess(len(message), 1000)
                self.assertIn("(201 characters)", message)
                self.assertIn("z0, z1, z10, z11, z2, z3, z4, ... (5 more values)", message)
                item["capabilities"] = ["Shader"]
                normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_core_magic_number_must_match_spirv(self) -> None:
        for value in (0, 0x03022307, 0x07230202, 0x07230204, 0xffffffff,
                      "0x03022307", "0x07230204", "0"):
            raw = copy.deepcopy(self.raw)
            raw["magic_number"] = value
            with self.subTest(value=value):
                with self.assertRaisesRegex(SpirvFormatError, "grammar.magic_number must equal 0x07230203"):
                    normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
        for value in (0x07230203, "0x07230203", str(0x07230203)):
            raw = copy.deepcopy(self.raw)
            raw["magic_number"] = value
            with self.subTest(value=value):
                result = normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                self.assertEqual(result["grammar"]["magic_number"], value)
                self.assertEqual(result["grammar"]["magic_number_numeric"], 0x07230203)

    def test_direct_grammar_rejects_unpaired_unicode_scalars(self) -> None:
        digest = str(self.source["grammar_sha256"])
        paths = [
            ("copyright", 0),
            ("instruction_printing_class", 1, "heading"),
            ("instructions", 1, "aliases", 0),
            ("instructions", 1, "operands", 2, "name"),
            ("instructions", 1, "extensions", 0),
            ("operand_kinds", 4, "enumerants", 1, "parameters", 0, "name"),
        ]
        for path in paths:
            for value in ("\ud800", "\udfff", "x\ud800y", "\ud83d\ude00"):
                with self.subTest(path=path, value=repr(value)):
                    raw = copy.deepcopy(self.raw)
                    target = raw
                    for part in path[:-1]:
                        target = target[part]
                    target[path[-1]] = value
                    with self.assertRaisesRegex(SpirvFormatError, "unpaired JSON Unicode surrogate"):
                        normalize_grammar(raw, self.source, digest)
        raw = copy.deepcopy(self.raw)
        raw["copyright"] = ["", "é\U0001f600"]
        raw["instructions"][1]["operands"][2]["name"] = "é\U0001f600"
        result = normalize_grammar(raw, self.source, digest)
        self.assertEqual(result["grammar"]["copyright"], raw["copyright"])
        self.assertIn("é\U0001f600".encode("utf-8"), canonical_json_bytes(result))

    def test_direct_normalizer_requires_consistent_source_provenance(self) -> None:
        digest = str(self.source["grammar_sha256"])
        invalid = [
            ({**self.source, "url": "\ud800"}, digest),
            ({**self.source, "name": "other"}, digest),
            ({**self.source, "grammar_path": "../outside.json"}, digest),
            ({**self.source, "revision": "x"}, digest),
            ({**self.source, "grammar_sha256": "x"}, digest),
            ({**self.source, 0: 1}, digest),
            ({k: v for k, v in self.source.items() if k != "url"}, digest),
            (self.source, "0" * 64),
            (self.source, None),
            (self.source, 1),
        ]
        for source, actual in invalid:
            with self.subTest(source=repr(source), digest=actual):
                with self.assertRaises(SpirvFormatError):
                    normalize_grammar(self.raw, source, actual)
        source = {**self.source, "url": "https://example.invalid/\U0001f600"}
        result = normalize_grammar(self.raw, source, digest)
        self.assertEqual(result["source"], source)
        self.assertIsNot(result["source"], source)
        self.assertIn("\U0001f600".encode("utf-8"), canonical_json_bytes(result))

    def test_source_lock_name_diagnostic_is_bounded_before_io(self) -> None:
        from unittest.mock import patch

        values = ["", "other", "\ud800", "x\nline"]
        values.extend(char * size for char in ("a", "\n", "\U000e0001", "😀")
                      for size in (63, 64, 65, 200))
        values.extend([None, True, 1, ["x" * 20000], {"bad": "x" * 20000}])
        for value in values:
            with self.subTest(value_type=type(value).__name__,
                              size=len(value) if isinstance(value, str) else None):
                with patch.object(Path, "is_file", side_effect=AssertionError("unexpected IO")):
                    with self.assertRaises(SpirvFormatError) as caught:
                        build_catalog(Path("unused"), {**self.source, "name": value})
                if isinstance(value, str):
                    expected = repr(value[:64])
                    if len(value) > 64:
                        expected += f"... ({len(value)} characters)"
                else:
                    expected = "(expected string)"
                message = str(caught.exception)
                self.assertEqual(message, "source lock: unsupported source name " + expected)
                self.assertTrue(message.isprintable())
                message.encode("utf-8")

    def test_direct_source_lock_rejects_invalid_unicode_before_io(self) -> None:
        from unittest.mock import patch

        for value in ("\ud800", "\udfff", "x\ud800y", "\ud83d\ude00"):
            with self.subTest(value=repr(value)):
                source = {**self.source, "url": value}
                with patch.object(Path, "is_file", side_effect=AssertionError("unexpected file inspection")), patch.object(Path, "read_bytes", side_effect=AssertionError("unexpected read")):
                    with self.assertRaisesRegex(SpirvFormatError, "unpaired JSON Unicode surrogate"):
                        build_catalog(Path("unused"), source)

    def test_direct_source_lock_rejects_non_string_keys(self) -> None:
        from unittest.mock import patch

        for key in (None, 0, True, b"bad", ("bad",), 1.5):
            for extra in ({}, {"unexpected": 1}):
                source = {**self.source, **extra, key: 1}
                with self.subTest(key=key, extra=extra):
                    with patch.object(Path, "is_file", side_effect=AssertionError("unexpected file inspection")), patch.object(Path, "read_bytes", side_effect=AssertionError("unexpected read")):
                        with self.assertRaisesRegex(SpirvFormatError, "only string keys"):
                            build_catalog(Path("unused"), source)

    def test_build_catalog_rejects_invalid_source_before_file_inspection(self) -> None:
        from unittest.mock import patch

        invalid = [
            {**self.source, "grammar_path": path}
            for path in ("../outside.json", "/tmp/outside.json", "other.json", None, 1, "")
        ]
        invalid += [
            {**self.source, key: value}
            for key, value in (
                ("revision", "x"), ("grammar_sha256", "x"), ("name", "other"),
                ("license", "other"), ("url", ""), ("unexpected", 1),
            )
        ]
        invalid += [
            {key: value for key, value in self.source.items() if key != missing}
            for missing in self.source
        ]
        with tempfile.TemporaryDirectory() as directory:
            for source in invalid:
                with self.subTest(source=source):
                    with patch.object(Path, "is_file", side_effect=AssertionError("unexpected file inspection")), patch.object(Path, "read_bytes", side_effect=AssertionError("unexpected read")):
                        with self.assertRaises(SpirvFormatError):
                            build_catalog(Path(directory), source)

    def test_unicode_walk_workspace_scales_with_depth(self) -> None:
        import tracemalloc
        from tools.isa.spirv_model import _require_unicode_scalars

        wide = ([{"meta": ["é", "😀", 1, None, True]}] * 100_000,
                dict.fromkeys(map(str, range(65_536)), "é"))
        for value in wide:
            if tracemalloc.is_tracing():
                _require_unicode_scalars(value, "fixture")
            else:
                tracemalloc.start()
                try:
                    _require_unicode_scalars(value, "fixture")
                    peak = tracemalloc.get_traced_memory()[1]
                finally:
                    tracemalloc.stop()
                self.assertLess(peak, 256 * 1024)
        for bad in ("\ud800", {"\udfff": 1}, {"key": ["\ud800"]}, {"key": {"\udfff": "ok"}}):
            with self.subTest(bad=repr(bad)):
                with self.assertRaisesRegex(SpirvFormatError, "unpaired JSON Unicode surrogate"):
                    _require_unicode_scalars(bad, "fixture")
                _require_unicode_scalars({"ok": ["é", "😀"]}, "fixture")
        deep = "ok"
        for _ in range(2000):
            deep = [deep]
        _require_unicode_scalars(deep, "fixture")

    def test_unicode_scalar_scan_does_not_copy_large_strings(self) -> None:
        import tracemalloc
        from tools.isa.spirv_model import _require_unicode_scalars

        for value in ("a" * 2_000_000, "é" * 2_000_000, "😀" * 2_000_000):
            with self.subTest(character=value[0]):
                if tracemalloc.is_tracing():
                    _require_unicode_scalars(value, "fixture")
                else:
                    tracemalloc.start()
                    try:
                        _require_unicode_scalars(value, "fixture")
                        peak = tracemalloc.get_traced_memory()[1]
                    finally:
                        tracemalloc.stop()
                    self.assertLess(peak, 256 * 1024)
        for scalar in ("\ud7ff", "\ue000", "\U0010ffff"):
            _require_unicode_scalars(scalar, "fixture")
        for surrogate in ("\ud800", "\udbff", "\udc00", "\udfff"):
            for value in (surrogate, {"key": ["ok" + surrogate]}, {surrogate: "ok"}):
                with self.assertRaisesRegex(SpirvFormatError, "unpaired JSON Unicode surrogate"):
                    _require_unicode_scalars(value, "fixture")
        _require_unicode_scalars("😀", "fixture")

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

    def test_enumerant_alias_collision_diagnostic_bounds_all_fields(self) -> None:
        def render(value: str, limit: int, quoted: bool = False) -> str:
            prefix = value[:limit]
            label = repr(prefix) if quoted or not prefix.isprintable() else prefix
            return label + (f"... ({len(value)} characters)" if len(value) > limit else "")

        for char in ("a", "\n", "\U000e0001", "😀"):
            for size in (1, 63, 64, 65, 200):
                value = char * size
                kind = "Synthetic" + value
                for alias in (False, True):
                    raw = copy.deepcopy(self.raw)
                    raw["operand_kinds"].append({
                        "category": "ValueEnum", "kind": kind,
                        "enumerants": [
                            {"enumerant": value, "value": 1},
                            {"enumerant": "Other" if alias else value, "value": 2,
                             "aliases": [value] if alias else []},
                        ],
                    })
                    expected = (
                        f"{render('operand kind ' + kind, 128)}: name or alias "
                        f"{render(value, 64, True)} collides with "
                        f"{render('spirv:enumerant:' + kind + ':1', 64)}"
                    )
                    with self.subTest(char=repr(char), size=size, alias=alias):
                        with self.assertRaises(SpirvFormatError) as caught:
                            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                        self.assertEqual(str(caught.exception), expected)
                        self.assertTrue(str(caught.exception).isprintable())
                        str(caught.exception).encode("utf-8")

    def test_qualified_enumerant_index_cannot_silently_overwrite(self) -> None:
        for first_alias in (False, True):
            for second_alias in (False, True):
                for reverse in (False, True):
                    raw = copy.deepcopy(self.raw)
                    first = {"category": "ValueEnum", "kind": "A",
                             "enumerants": [{"enumerant": "OtherA" if first_alias else "B.C",
                                             "value": 1, "aliases": ["B.C"] if first_alias else []}]}
                    second = {"category": "ValueEnum", "kind": "A.B",
                              "enumerants": [{"enumerant": "OtherB" if second_alias else "C",
                                              "value": 1, "aliases": ["C"] if second_alias else []}]}
                    raw["operand_kinds"].extend([second, first] if reverse else [first, second])
                    with self.subTest(first_alias=first_alias, second_alias=second_alias, reverse=reverse):
                        with self.assertRaisesRegex(SpirvFormatError, "duplicate qualified enumerant name"):
                            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_qualified_enumerant_collision_diagnostic_is_bounded(self) -> None:
        for char in ("a", "\n", "\U000e0001", "😀"):
            for length in (1, 59, 60, 61, 62, 200):
                value = char * length
                key = f"A.B.{value}"
                expected = repr(key[:64])
                if len(key) > 64:
                    expected += f"... ({len(key)} characters)"
                first = {"category": "ValueEnum", "kind": "A",
                         "enumerants": [{"enumerant": f"B.{value}", "value": 1}]}
                second = {"category": "ValueEnum", "kind": "A.B",
                          "enumerants": [{"enumerant": value, "value": 1}]}
                for reverse in (False, True):
                    raw = copy.deepcopy(self.raw)
                    raw["operand_kinds"].extend([second, first] if reverse else [first, second])
                    with self.subTest(char=repr(char), length=length, reverse=reverse):
                        with self.assertRaises(SpirvFormatError) as caught:
                            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                        message = str(caught.exception)
                        self.assertEqual(message, "duplicate qualified enumerant name: " + expected)
                        self.assertTrue(message.isprintable())
                        message.encode("utf-8")

    def test_capabilities_come_only_from_exact_capability_kind(self) -> None:
        for is_alias in (False, True):
            for prepend in (False, True):
                raw = copy.deepcopy(self.raw)
                fake = {"category": "ValueEnum", "kind": "Capability.Fake",
                        "enumerants": [{"enumerant": "Other" if is_alias else "X",
                                        "value": 1, "aliases": ["X"] if is_alias else []}]}
                raw["operand_kinds"].insert(0 if prepend else len(raw["operand_kinds"]), fake)
                with self.subTest(is_alias=is_alias, prepend=prepend):
                    catalog = normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    self.assertEqual(catalog["enumerant_name_index"]["Capability.Fake.X"]["kind"],
                                     "Capability.Fake")
                    raw["instructions"][1]["capabilities"] = ["Fake.X"]
                    with self.assertRaisesRegex(SpirvFormatError, "unknown capabilities: Fake.X"):
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
        for is_alias in (False, True):
            raw = copy.deepcopy(self.raw)
            capability = next(item for item in raw["operand_kinds"] if item["kind"] == "Capability")
            capability["enumerants"].append(
                {"enumerant": "NewCapability" if is_alias else "Fake.X",
                 "value": 123456, "aliases": ["Fake.X"] if is_alias else []})
            raw["instructions"][1]["capabilities"] = ["Fake.X"]
            with self.subTest(genuine_alias=is_alias):
                catalog = normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                self.assertEqual(catalog["enumerant_name_index"]["Capability.Fake.X"]["kind"],
                                 "Capability")

    def test_unknown_kind_diagnostics_are_bounded(self) -> None:
        values = ["Ordinary", "日本語", "x\nline", "\u202e"]
        values.extend(char * size for char in ("a", "\n", "😀") for size in (63, 64, 65, 127, 128, 129, 200))

        def label(value, limit):
            prefix = value[:limit]
            rendered = prefix if prefix.isprintable() else repr(prefix)
            return rendered if len(value) <= limit else rendered + f"... ({len(value)} characters)"

        for value in values:
            for target in ("operand", "opname", "base", "composite", "parameter", "enumerant"):
                raw = copy.deepcopy(self.raw)
                instruction = raw["instructions"][1]
                composite = raw["operand_kinds"][-1]
                enumerant = raw["operand_kinds"][4]["enumerants"][1]
                if target in ("operand", "opname"):
                    if target == "opname":
                        instruction["opname"] = value
                    missing = value if target == "operand" else "Missing"
                    instruction["operands"][0]["kind"] = missing
                    where = f"{instruction['opname']}.operands[0]"
                    expected = f"{label(where, 128)}: unknown operand kind {label(missing, 64)}"
                elif target in ("base", "composite"):
                    if target == "composite":
                        composite["kind"] = value
                    missing = value if target == "base" else "Missing"
                    composite["bases"][0] = missing
                    expected = f"operand kind {label(composite['kind'], 64)}.bases[0]: unknown kind {label(missing, 64)}"
                else:
                    if target == "enumerant":
                        enumerant["enumerant"] = value
                    missing = value if target == "parameter" else "Missing"
                    enumerant["parameters"][0]["kind"] = missing
                    where = f"MemoryAccess.{enumerant['enumerant']}.parameters[0]"
                    expected = f"{label(where, 128)}: unknown operand kind {label(missing, 64)}"
                with self.subTest(target=target, value=repr(value)):
                    with self.assertRaises(SpirvFormatError) as error:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(error.exception)
                    self.assertEqual(message, expected)
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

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

    def test_unexpected_grammar_field_diagnostics_escape_controls(self) -> None:
        for key in ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00", "\t", "\x7f", "\u200b"):
            for prefix in ("", "bad"):
                name = prefix + key
                for nested in (False, True):
                    raw = copy.deepcopy(self.raw)
                    target = raw["instructions"][0] if nested else raw
                    target[name] = 0
                    with self.subTest(key=repr(name), nested=nested):
                        with self.assertRaises(SpirvFormatError) as raised:
                            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                        message = str(raised.exception)
                        self.assertTrue(message.endswith("unexpected fields: " + repr(name)))
                        self.assertNotIn(key, message)
                        message.encode("utf-8")

    def test_unexpected_field_diagnostics_are_bounded_and_printable(self) -> None:
        from tools.isa.spirv_model import _check_keys

        cases = (
            (["semantics"], "semantics"),
            ([""], "''"),
            (["bad\nkey"], repr("bad\nkey")),
            (["\x1b" * 4096], repr("\x1b" * 64) + "... (4096 characters)"),
            (["\ud800" * 4096], repr("\ud800" * 64) + "... (4096 characters)"),
            (["\U0001f600" * 65], "\U0001f600" * 64 + "... (65 characters)"),
            ([f"key{i:02}" for i in range(12)],
             ", ".join(f"key{i:02}" for i in range(8)) + ", ... (4 more fields)"),
            (["a" * 64], "a" * 64),
        )
        for keys, expected in cases:
            with self.subTest(expected=expected):
                with self.assertRaises(SpirvFormatError) as raised:
                    _check_keys({"required": 1, **dict.fromkeys(keys, 0)},
                                {"required"}, {"optional"}, "grammar")
                message = str(raised.exception)
                self.assertEqual(message, f"grammar has unexpected fields: {expected}")
                self.assertTrue(message.isprintable())
                self.assertLess(len(message.encode("utf-8")), 6000)
        _check_keys({"required": 1, "optional": 2}, {"required"}, {"optional"}, "grammar")
        with self.assertRaisesRegex(SpirvFormatError, "missing fields: required$"):
            _check_keys({"bad\nkey": 1}, {"required"}, set(), "grammar")
        with self.assertRaisesRegex(SpirvFormatError, "only string keys"):
            _check_keys({1: 2}, set(), set(), "grammar")


    def test_unexpected_field_selection_is_order_independent(self) -> None:
        from tools.isa.spirv_model import _check_keys

        keys = [f"key{i:06}" for i in range(10000)]
        expected = ", ".join(keys[:8]) + ", ... (9992 more fields)"
        for order in (keys, list(reversed(keys)), keys[::2] + keys[1::2]):
            with self.subTest(first=order[0], second=order[1]):
                value = {"required": 1, "optional": 2, **dict.fromkeys(order, 0)}
                with self.assertRaises(SpirvFormatError) as raised:
                    _check_keys(value, {"required"}, {"optional"}, "grammar")
                self.assertEqual(str(raised.exception),
                                 f"grammar has unexpected fields: {expected}")
                del value["required"]
                with self.assertRaisesRegex(SpirvFormatError, "missing fields: required$"):
                    _check_keys(value, {"required"}, {"optional"}, "grammar")

    def test_duplicate_list_diagnostics_escape_controls(self) -> None:
        for field in ("aliases", "capabilities", "extensions"):
            for name in ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00", "\t", "\x7f", "\u200b"):
                raw = copy.deepcopy(self.raw)
                raw["instructions"][1][field] = [name, name]
                with self.subTest(field=field, name=repr(name)):
                    with self.assertRaises(SpirvFormatError) as raised:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(raised.exception)
                    self.assertTrue(message.endswith(field + " contains duplicates: " + repr(name)))
                    self.assertNotIn(name, message)
                    message.encode("utf-8")
        raw = copy.deepcopy(self.raw)
        raw["instructions"][1]["aliases"] = ["z", "a", "z", "a"]
        with self.assertRaisesRegex(SpirvFormatError, "aliases contains duplicates: a, z$"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_duplicate_list_diagnostics_are_bounded(self) -> None:
        from tools.isa.spirv_model import _string_list

        keys = [f"k{i:02}" for i in range(12)]
        cases = (
            (["a", "z", "z", "a"], "a, z"),
            (["a" * 64] * 2, "a" * 64),
            (["a" * 65] * 2, "a" * 64 + "... (65 characters)"),
            (["\x1b" * 4096] * 2, repr("\x1b" * 64) + "... (4096 characters)"),
            (["\U0001f600" * 65] * 2, "\U0001f600" * 64 + "... (65 characters)"),
            (list(reversed(keys)) * 2, ", ".join(keys[:8]) + ", ... (4 more values)"),
            (["x\nline"] * 2, repr("x\nline")),
        )
        for values, expected in cases:
            with self.subTest(expected=expected):
                with self.assertRaises(SpirvFormatError) as raised:
                    _string_list(values, "aliases")
                message = str(raised.exception)
                self.assertEqual(message, "aliases contains duplicates: " + expected)
                self.assertTrue(message.isprintable())
        self.assertEqual(_string_list(["a", "b"], "aliases"), ["a", "b"])

    def test_duplicate_list_diagnostics_count_distinct_values_independent_of_order(self) -> None:
        from tools.isa.spirv_model import _string_list

        keys = [f"k{i:05}" for i in range(10_000)]
        expected = "aliases contains duplicates: " + ", ".join(keys[:8]) + ", ... (9992 more values)"
        for values in (keys * 3, keys[::-1] * 3, keys + keys[::-1] + keys):
            with self.assertRaises(SpirvFormatError) as raised:
                _string_list(values, "aliases")
            self.assertEqual(str(raised.exception), expected)
        # A later invalid value still takes precedence over duplicate reporting.
        with self.assertRaisesRegex(SpirvFormatError, r"aliases\[2\] must be a non-empty string"):
            _string_list(["a", "a", None], "aliases")
        self.assertEqual(_string_list(keys[::-1], "aliases"), keys[::-1])

    def test_invalid_integer_literal_diagnostics_are_bounded(self) -> None:
        from tools.isa.spirv_model import _numeric_enumerant

        for value in ("bad", "x" * 64, "x" * 65, "\x1b" * 4096,
                      "\U0001f600" * 65, "0x" + "f" * 5000 + "g"):
            with self.subTest(value=value[:10]):
                label = repr(value[:64])
                if len(value) > 64:
                    label += f"... ({len(value)} characters)"
                with self.assertRaises(SpirvFormatError) as raised:
                    _numeric_enumerant(value, "word")
                self.assertEqual(str(raised.exception), "word is not an integer literal: " + label)
                self.assertTrue(str(raised.exception).isprintable())
                self.assertIsInstance(raised.exception.__cause__, ValueError)
        for value, numeric in ((0, 0), ("0xFFFFFFFF", 0xffffffff), ("42", 42), ("0b11", 3)):
            self.assertEqual(_numeric_enumerant(value, "word"), (value, numeric))
        for value in (-1, 0x100000000, "0x100000000"):
            with self.assertRaisesRegex(SpirvFormatError, "outside the 32-bit"):
                _numeric_enumerant(value, "word")
        with self.assertRaisesRegex(SpirvFormatError, "integer or integer string"):
            _numeric_enumerant(True, "word")

    def test_invalid_version_diagnostics_are_bounded(self) -> None:
        from tools.isa.spirv_model import _version

        for value in ("bad", "x" * 64, "x" * 65, "\x1b" * 4096,
                      "\U0001f600" * 65, "1." + "9" * 5000 + "x", "1.0\n"):
            with self.subTest(value=value[:10]):
                label = repr(value[:64])
                if len(value) > 64:
                    label += f"... ({len(value)} characters)"
                with self.assertRaises(SpirvFormatError) as raised:
                    _version(value, "instruction.version")
                self.assertEqual(str(raised.exception), "instruction.version has invalid SPIR-V version " + label)
                self.assertTrue(str(raised.exception).isprintable())
        for value in ("None", "0.0", "1.6", "10.20", "1." + "9" * 100):
            self.assertEqual(_version(value, "instruction.version"), value)
        for value in (None, "", 1, True):
            with self.assertRaisesRegex(SpirvFormatError, "must be a non-empty string"):
                _version(value, "instruction.version")
        with self.assertRaisesRegex(SpirvFormatError, "unpaired JSON Unicode surrogate"):
            _version("\ud800", "instruction.version")

    def test_category_and_canonical_alias_diagnostics_escape_controls(self) -> None:
        values = ["x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00", "\t", "\x7f", "\u200b", "Ordinary", "日本語"]
        values.extend(char * size for char in ("a", "\n", "\U000e0001", "😀") for size in (63, 64, 65, 200))
        for value in values:
            for target in ("category", "instruction", "enumerant"):
                raw = copy.deepcopy(self.raw)
                if target == "category":
                    raw["operand_kinds"][0]["category"] = value
                    prefix = "operand_kinds[0].category is unknown: "
                elif target == "instruction":
                    raw["instructions"][1]["opname"] = value
                    raw["instructions"][1]["aliases"] = [value]
                    prefix = "instructions[1].aliases repeats canonical name "
                else:
                    raw["operand_kinds"][4]["enumerants"][1]["enumerant"] = value
                    raw["operand_kinds"][4]["enumerants"][1]["aliases"] = [value]
                    prefix = "operand_kinds[4].enumerants[1].aliases repeats canonical name "
                with self.subTest(target=target, value=repr(value)):
                    with self.assertRaises(SpirvFormatError) as raised:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(raised.exception)
                    prefix_value = value[:64]
                    expected = prefix_value if prefix_value.isprintable() else repr(prefix_value)
                    if len(value) > 64:
                        expected += f"... ({len(value)} characters)"
                    self.assertEqual(message, prefix + expected)
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

    def test_duplicate_json_keys_and_nan_are_rejected(self) -> None:
        with self.assertRaisesRegex(SpirvFormatError, "duplicate JSON object key"):
            parse_json_bytes(b'{"x": 1, "x": 2}', "duplicate.json")
        with self.assertRaisesRegex(SpirvFormatError, "non-standard JSON constant"):
            parse_json_bytes(b'{"x": NaN}', "nan.json")


    @unittest.skipUnless(hasattr(sys, "set_int_max_str_digits"),
                         "requires Python integer conversion limit")
    def test_json_integer_conversion_failure_is_a_format_error(self) -> None:
        old_limit = sys.get_int_max_str_digits()
        try:
            sys.set_int_max_str_digits(640)
            for sign in (b"", b"-"):
                digits = sign + b"9" * 641
                for data in (digits, b'{"n":' + digits + b"}",
                             b"[" + digits + b"]"):
                    with self.subTest(sign=sign, length=len(data)):
                        with self.assertRaisesRegex(
                            SpirvFormatError, "oversized.json: invalid JSON numeric value"
                        ):
                            parse_json_bytes(data, "oversized.json")
            self.assertEqual(parse_json_bytes(b'{"n":42}', "valid.json"), {"n": 42})
            self.assertEqual(parse_json_bytes(b"9" * 640, "valid.json"), 10**640 - 1)
        finally:
            sys.set_int_max_str_digits(old_limit)


    def test_json_float_overflow_is_rejected(self) -> None:
        for token in (b"1e9999", b"-1e9999", b"1.2E+9999"):
            for data in (token, b'{"x":' + token + b"}", b"[" + token + b"]"):
                with self.subTest(data=data):
                    with self.assertRaisesRegex(SpirvFormatError, "non-finite JSON numeric value"):
                        parse_json_bytes(data, "overflow.json")
        self.assertEqual(parse_json_bytes(b'{"x":1.25}', "valid.json"), {"x": 1.25})
        self.assertEqual(parse_json_bytes(b"[-1e100,0.0]", "valid.json"), [-1e100, 0.0])

    def test_json_decoder_recursion_failure_is_a_format_error(self) -> None:
        from unittest.mock import patch

        # Decoder depth limits vary across Python versions and implementations.
        with patch("tools.isa.spirv_model.json.loads", side_effect=RecursionError("depth")):
            with self.assertRaisesRegex(
                SpirvFormatError, "deep.json: JSON nesting exceeds decoder limit"
            ):
                parse_json_bytes(b"[[0]]", "deep.json")
        self.assertEqual(parse_json_bytes(b"[[0]]", "valid.json"), [[0]])


    def test_json_unpaired_surrogates_are_rejected(self) -> None:
        for token in (br'"\ud800"', br'"\udfff"', br'"\ud800x"', br'"\ud800\ud800"'):
            for data in (token, b'[' + token + b']', b'{"nested":[' + token + b']}',
                         b'{' + token + b':0}'):
                with self.subTest(data=data):
                    with self.assertRaisesRegex(
                        SpirvFormatError, "surrogate.json: unpaired JSON Unicode surrogate"
                    ):
                        parse_json_bytes(data, "surrogate.json")

    def test_json_unicode_scalar_values_round_trip(self) -> None:
        for data, expected in (
            (br'"\ud83d\ude00"', "\U0001f600"),
            ('"é"'.encode("utf-8"), "é"),
            (br'{"\ud83d\ude00":["\u00e9",42]}', {"\U0001f600": ["é", 42]}),
            (b"null", None),
            (b"1.25", 1.25),
        ):
            with self.subTest(data=data):
                value = parse_json_bytes(data, "valid.json")
                self.assertEqual(value, expected)
                self.assertEqual(parse_json_bytes(canonical_json_bytes(value), "roundtrip.json"), expected)


    def test_json_loader_enforces_byte_budget_even_after_descriptor_stat(self) -> None:
        import os
        from types import SimpleNamespace
        from unittest.mock import patch
        from tools.isa import spirv_model as model
        from tools.isa.spirv_model import load_json

        with tempfile.TemporaryDirectory() as directory, patch(
            "tools.isa.spirv_model.MAX_JSON_BYTES", 32
        ):
            path = Path(directory) / "input.json"
            for size in (31, 32, 33):
                with self.subTest(size=size):
                    path.write_bytes(b"{}" + b" " * (size - 2))
                    if size <= 32:
                        self.assertEqual(load_json(path), {})
                    else:
                        with patch("tools.isa.spirv_model.os.open", side_effect=AssertionError("oversized file opened")) as opened:
                            with self.assertRaisesRegex(SpirvFormatError, "exceeds 32 bytes"):
                                load_json(path)
                            opened.assert_not_called()
                        self.assertEqual(path.read_bytes(), b"{}" + b" " * (size - 2))
            original = os.fstat
            original_stat = Path.stat

            def stale(info):
                return SimpleNamespace(
                    st_mode=info.st_mode, st_dev=info.st_dev, st_ino=info.st_ino,
                    st_size=reported_size, st_mtime_ns=info.st_mtime_ns, st_ctime_ns=info.st_ctime_ns,
                )

            def stale_size(fd):
                return stale(original(fd))

            def stale_path(instance, *args, **kwargs):
                info = original_stat(instance, *args, **kwargs)
                return stale(info) if instance == path else info

            # Both metadata snapshots agree; the actual read distinguishes the cases.
            fdopen, close = os.fdopen, os.close
            reads, acquired, closed = [], [], []

            class ReadWitness:
                def __init__(self, fd, *args, **kwargs):
                    acquired.append(fd)
                    self.stream = fdopen(fd, *args, **kwargs)

                def __enter__(self):
                    self.stream.__enter__()
                    return self

                def read(self, size=-1):
                    reads.append(size)
                    return self.stream.read(size)

                def __exit__(self, *args):
                    return self.stream.__exit__(*args)

            def close_witness(fd):
                closed.append(fd)
                close(fd)

            for reported_size, size in ((32, 2), (32, 31), (32, 32), (32, 33), (31, 31), (31, 32), (0, 2)):
                with self.subTest(reported_size=reported_size, size=size):
                    payload = b"{}" + b" " * (size - 2)
                    path.write_bytes(payload)
                    reads.clear()
                    acquired.clear()
                    closed.clear()
                    with patch.object(Path, "stat", stale_path), patch(
                        "tools.isa.spirv_model.os.fstat", side_effect=stale_size
                    ), patch.object(os, "fdopen", side_effect=ReadWitness), patch.object(
                        os, "close", side_effect=close_witness
                    ), patch.object(model, "parse_json_bytes", wraps=model.parse_json_bytes) as parser:
                        if size == reported_size:
                            self.assertEqual(load_json(path), {})
                            parser.assert_called_once_with(payload, str(path))
                        else:
                            diagnostic = "exceeds 32 bytes" if size > 32 else "changed or was incompletely read"
                            with self.assertRaisesRegex(SpirvFormatError, diagnostic):
                                load_json(path)
                            parser.assert_not_called()
                    self.assertEqual(reads, [33])
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(closed, acquired)
                    with self.assertRaises(OSError):
                        original(acquired[0])
                    self.assertEqual(path.read_bytes(), payload)
                    path.write_bytes(b"{}")
                    self.assertEqual(load_json(path), {})

    def test_duplicate_json_key_diagnostics_are_safe_text(self) -> None:
        import json

        keys = ("\ud800", "\udfff", "x\nline", "\r", "\x1b", "\u202e",
                "é", "\U0001f600", "normal", "a'b", "\\n")
        for key in keys:
            token = json.dumps(key).encode("ascii")
            obj = b"{" + token + b":0," + token + b":1}"
            for data in (obj, b"[" + obj + b"]", b'{"nested":' + obj + b"}"):
                with self.subTest(key=repr(key), data=data):
                    with self.assertRaises(SpirvFormatError) as raised:
                        parse_json_bytes(data, "duplicate.json")
                    message = str(raised.exception)
                    self.assertEqual(message, f"duplicate JSON object key: {key!r}")
                    message.encode("utf-8")
                    for character in ("\n", "\r", "\x1b", "\u202e"):
                        self.assertNotIn(character, message)
            if key not in ("\ud800", "\udfff"):
                self.assertEqual(parse_json_bytes(json.dumps({key: 1}).encode("ascii"),
                                                  "valid.json"), {key: 1})


    def test_duplicate_json_key_diagnostic_is_bounded_before_escaping(self) -> None:
        import json

        mixed = "a\'\"\\é\U0001f600\u202e" * 10
        keys = ("", mixed[:64], mixed[:65], "a" * 64, "a" * 65, "\ud800" * 4096,
                "\U0001f600" * 4096, "\x1b" * 4096, "\U0010ffff" * 4096)
        for key in keys:
            with self.subTest(length=len(key), prefix=repr(key[:2])):
                token = json.dumps(key).encode("ascii")
                obj = b"{" + token + b":0," + token + b":1}"
                for data in (obj, b"[" + obj + b"]", b'{"nested":' + obj + b"}"):
                    with self.assertRaises(SpirvFormatError) as raised:
                        parse_json_bytes(data, "duplicate.json")
                    expected = f"duplicate JSON object key: {key[:64]!r}"
                    if len(key) > 64:
                        expected += f"... ({len(key)} characters)"
                    message = str(raised.exception)
                    self.assertEqual(message, expected)
                    self.assertLess(len(message.encode("utf-8")), 768)
                    self.assertNotIn("\x1b", message)
                    self.assertNotIn("\u202e", message)
                if "\ud800" not in key:
                    self.assertEqual(parse_json_bytes(json.dumps({key: 1}).encode("ascii"),
                                                      "valid.json"), {key: 1})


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

    def test_catalog_generation_is_byte_deterministic(self) -> None:
        again = build_catalog(self.root, self.source)
        self.assertEqual(canonical_json_bytes(self.catalog), canonical_json_bytes(again))

    def test_shared_json_loader_refuses_parseable_premature_eof(self) -> None:
        import os
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        prefix = b'{"x":1}'
        real_fdopen = os.fdopen

        class ShortRead:
            def __init__(self, *args, **kwargs):
                self.stream = real_fdopen(*args, **kwargs)

            def __enter__(self):
                return self

            def __exit__(self, *exc):
                self.stream.close()

            def read(self, limit):
                return self.stream.read(min(limit, len(prefix)))

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            original = prefix + b" INVALID"
            path.write_bytes(original)
            with patch("tools.isa.spirv_model.os.fdopen", ShortRead):
                with self.assertRaisesRegex(SpirvFormatError, "incompletely read"):
                    load_json(path)
            self.assertEqual(path.read_bytes(), original)
            path.write_bytes(prefix)
            self.assertEqual(load_json(path), {"x": 1})

    @unittest.skipUnless(sys.platform != "win32", "POSIX symlink replacement fixture")
    def test_shared_json_loader_rechecks_initial_path_identity(self) -> None:
        import os
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        real_open = os.open
        for kind in ("clean", "retarget", "same-target", "replace"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                first, second, path = root / "first", root / "second", root / "input.json"
                first.write_bytes(b'{"x":1}')
                second.write_bytes(b'{"x":2}')
                path.symlink_to(first)
                descriptors = []

                def opening(target, flags):
                    if kind != "clean":
                        path.unlink()
                        if kind == "replace":
                            path.write_bytes(b'{"x":3}')
                        else:
                            path.symlink_to(second if kind == "retarget" else first)
                    fd = real_open(target, flags)
                    descriptors.append(fd)
                    return fd

                with patch("tools.isa.spirv_model.os.open", opening):
                    if kind in ("clean", "same-target"):
                        self.assertEqual(load_json(path), {"x": 1})
                    else:
                        with self.assertRaisesRegex(SpirvFormatError, "pathname changed before read"):
                            load_json(path)
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(first.read_bytes(), b'{"x":1}')
                self.assertEqual(second.read_bytes(), b'{"x":2}')
                self.assertEqual(load_json(path), {"x": {"retarget": 2, "replace": 3}.get(kind, 1)})

    @unittest.skipUnless(sys.platform != "win32", "POSIX symlink replacement fixture")
    def test_shared_json_loader_rechecks_path_after_read(self) -> None:
        import os
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        real_fdopen = os.fdopen
        for kind in ("clean", "retarget", "missing", "same-target"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                first, second, path = root / "first", root / "second", root / "input.json"
                first.write_bytes(b'{"x":1}')
                second.write_bytes(b'{"x":2}')
                path.symlink_to(first)
                descriptors = []

                class ChangingRead:
                    def __init__(self, fd, *args, **kwargs):
                        descriptors.append(fd)
                        self.stream = real_fdopen(fd, *args, **kwargs)

                    def __enter__(self):
                        return self

                    def __exit__(self, *exc):
                        self.stream.close()

                    def read(self, limit):
                        data = self.stream.read(limit)
                        if kind != "clean":
                            path.unlink()
                            if kind != "missing":
                                path.symlink_to(second if kind == "retarget" else first)
                        return data

                with patch("tools.isa.spirv_model.os.fdopen", ChangingRead):
                    if kind in ("clean", "same-target"):
                        self.assertEqual(load_json(path), {"x": 1})
                    else:
                        diagnostic = "cannot read" if kind == "missing" else "pathname changed"
                        with self.assertRaisesRegex(SpirvFormatError, diagnostic):
                            load_json(path)
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(first.read_bytes(), b'{"x":1}')
                self.assertEqual(second.read_bytes(), b'{"x":2}')
                if not path.exists():
                    path.symlink_to(first)
                self.assertEqual(load_json(path), {"x": 2 if kind == "retarget" else 1})

    def test_shared_json_loader_rechecks_descriptor_after_read(self) -> None:
        import os
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        real_fdopen = os.fdopen
        real_fstat = os.fstat
        for kind in ("rewrite", "append", "truncate", "clean", "final-fstat-error"):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "input.json"
                original = b'{"x":1}'
                path.write_bytes(original)
                before = path.stat()
                descriptors = []
                calls = []

                class ChangingRead:
                    def __init__(self, fd, *args, **kwargs):
                        descriptors.append(fd)
                        self.stream = real_fdopen(fd, *args, **kwargs)

                    def __enter__(self):
                        return self

                    def __exit__(self, *exc):
                        self.stream.close()

                    def read(self, limit):
                        data = self.stream.read(limit)
                        if kind == "rewrite":
                            path.write_bytes(b'{"x":2}')
                            os.utime(path, ns=(before.st_atime_ns, before.st_mtime_ns + 2_000_000_000))
                        elif kind == "append":
                            path.write_bytes(data + b" ")
                        elif kind == "truncate":
                            path.write_bytes(b"{}")
                        return data

                def tracked_stat(fd):
                    calls.append(fd)
                    if kind == "final-fstat-error" and len(calls) == 2:
                        raise OSError("injected final failure")
                    return real_fstat(fd)

                with patch("tools.isa.spirv_model.os.fdopen", ChangingRead), patch(
                    "tools.isa.spirv_model.os.fstat", side_effect=tracked_stat
                ):
                    if kind == "clean":
                        self.assertEqual(load_json(path), {"x": 1})
                    else:
                        diagnostic = "cannot read" if kind == "final-fstat-error" else "changed during read"
                        with self.assertRaisesRegex(SpirvFormatError, diagnostic):
                            load_json(path)
                self.assertEqual(len(calls), 2)
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    real_fstat(descriptors[0])
                path.write_bytes(b'{"x":3}')
                self.assertEqual(load_json(path), {"x": 3})

    def test_pinned_grammar_uses_bounded_descriptor_read(self) -> None:
        import os
        from types import SimpleNamespace
        from unittest.mock import patch

        source = source_for(self.data)
        with tempfile.TemporaryDirectory() as directory, patch(
            "tools.isa.spirv_model.MAX_JSON_BYTES", len(self.data)
        ):
            root = Path(directory)
            path = root / str(source["grammar_path"])
            path.parent.mkdir(parents=True)
            path.write_bytes(self.data)
            expected = build_catalog(root, source)
            path.write_bytes(self.data + b" ")
            with self.assertRaisesRegex(SpirvFormatError, f"exceeds {len(self.data)} bytes"):
                build_catalog(root, source)
            # Both metadata snapshots must agree; only the size is stale.
            # Keep real identity and timestamps, and prove the bounded read
            # itself rejects the extra byte before hashing or parsing.
            original_stat = Path.stat
            original_fstat = os.fstat
            original_fdopen = os.fdopen
            reads = []

            def stale_size(info):
                fields = ("st_mode", "st_dev", "st_ino", "st_mtime_ns", "st_ctime_ns")
                return SimpleNamespace(
                    **{field: getattr(info, field) for field in fields},
                    st_size=len(self.data),
                )

            def pathname_stat(target, *args, **kwargs):
                info = original_stat(target, *args, **kwargs)
                return stale_size(info) if target == path else info

            def descriptor_stat(fd):
                return stale_size(original_fstat(fd))

            def tracked_fdopen(fd, *args, **kwargs):
                stream = original_fdopen(fd, *args, **kwargs)
                read = stream.read

                def tracked_read(size):
                    reads.append(size)
                    return read(size)

                stream.read = tracked_read
                return stream

            with patch.object(Path, "stat", pathname_stat), patch(
                "tools.isa.spirv_model.os.fstat", side_effect=descriptor_stat
            ), patch("tools.isa.spirv_model.os.fdopen", side_effect=tracked_fdopen):
                with self.assertRaisesRegex(SpirvFormatError, f"exceeds {len(self.data)} bytes"):
                    build_catalog(root, source)
            self.assertEqual(reads, [len(self.data) + 1])
            path.write_bytes(self.data)
            self.assertEqual(build_catalog(root, source), expected)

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

    def test_schema_version_requires_exact_json_integer(self) -> None:
        for target in ("catalog", "support"):
            for version in (True, False, 1.0, 0.0, 2, 0, "1", None, [], {}):
                with self.subTest(target=target, version=version):
                    catalog = copy.deepcopy(self.catalog)
                    support = empty_support(str(self.source["grammar_sha256"]))
                    (catalog if target == "catalog" else support)["schema_version"] = version
                    reason = "catalog must" if target == "catalog" else "support overlay must"
                    with self.assertRaisesRegex(SpirvFormatError, reason):
                        validate_support(catalog, support, REPO_ROOT)
        counts = validate_support(
            self.catalog, empty_support(str(self.source["grammar_sha256"])), REPO_ROOT
        )
        self.assertEqual(counts["decode"]["missing"], 2)

    def test_matching_but_invalid_catalog_source_is_rejected(self) -> None:
        keys = ("name", "revision", "grammar_sha256")
        invalid = {
            "name": (None, "", "other", 7, []),
            "revision": (None, "", "a" * 39, "A" * 40, "g" * 40, 7, []),
            "grammar_sha256": (None, "", "a" * 63, "A" * 64, "g" * 64, 7, []),
            "license": (None, "GPL"),
            "grammar_path": (None, "../outside", "/absolute", "other.json"),
            "url": (None, ""),
        }
        for key, values in invalid.items():
            for value in values:
                with self.subTest(key=key, value=value):
                    catalog = copy.deepcopy(self.catalog)
                    catalog["source"][key] = value
                    support = empty_support(str(self.source["grammar_sha256"]))
                    support["catalog_source"] = {k: catalog["source"][k] for k in keys}
                    with self.assertRaisesRegex(SpirvFormatError, r"catalog\.source"):
                        validate_support(catalog, support, REPO_ROOT)
        for key in self.source:
            with self.subTest(missing=key):
                catalog = copy.deepcopy(self.catalog)
                del catalog["source"][key]
                support = empty_support(str(self.source["grammar_sha256"]))
                support["catalog_source"] = {k: catalog["source"].get(k) for k in keys}
                with self.assertRaisesRegex(SpirvFormatError, r"catalog\.source"):
                    validate_support(catalog, support, REPO_ROOT)
        for key in keys:
            support = empty_support(str(self.source["grammar_sha256"]))
            support["catalog_source"][key] = "different"
            with self.assertRaisesRegex(SpirvFormatError, "does not match catalog"):
                validate_support(self.catalog, support, REPO_ROOT)
        counts = validate_support(
            self.catalog, empty_support(str(self.source["grammar_sha256"])), REPO_ROOT
        )
        self.assertEqual(counts["decode"]["missing"], 2)

    def test_coverage_requires_canonical_numeric_instruction_identity(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        for opcode in (True, False, 5.0, "5", None, -1, 65536, [], {}):
            with self.subTest(opcode=opcode):
                catalog = copy.deepcopy(self.catalog)
                catalog["instructions"][1]["opcode"] = opcode
                with self.assertRaisesRegex(SpirvFormatError, "opcode must be a 16-bit unsigned integer"):
                    validate_support(catalog, support, REPO_ROOT)
        catalog = copy.deepcopy(self.catalog)
        del catalog["instructions"][1]["opcode"]
        with self.assertRaisesRegex(SpirvFormatError, "opcode must be a 16-bit unsigned integer"):
            validate_support(catalog, support, REPO_ROOT)
        for identity in ("", "spirv:opcode:05", "spirv:opcode:6", "OpSyntheticAdd",
                         "spirv:opcode:+5", "spirv:opcode:5\n"):
            with self.subTest(identity=identity):
                catalog = copy.deepcopy(self.catalog)
                catalog["instructions"][1]["id"] = identity
                with self.assertRaisesRegex(SpirvFormatError, "id does not match opcode"):
                    validate_support(catalog, support, REPO_ROOT)
        for opcode in (5, 65535):
            catalog = copy.deepcopy(self.catalog)
            catalog["instructions"][1].update(opcode=opcode, id=f"spirv:opcode:{opcode}")
            counts = validate_support(catalog, support, REPO_ROOT)
            self.assertEqual(counts["decode"]["missing"], 2)
        catalog = copy.deepcopy(self.catalog)
        catalog["instructions"].append(copy.deepcopy(catalog["instructions"][1]))
        with self.assertRaisesRegex(SpirvFormatError, "duplicate instruction ID"):
            validate_support(catalog, support, REPO_ROOT)


    def test_coverage_non_string_instruction_id_diagnostic_is_bounded(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        for identity in (None, True, 10**4000, 1.5, ["x"*4096], {"key": "x"*4096}):
            with self.subTest(kind=type(identity).__name__):
                catalog = copy.deepcopy(self.catalog)
                catalog["instructions"][1]["id"] = identity
                with self.assertRaises(SpirvFormatError) as caught:
                    validate_support(catalog, support, REPO_ROOT)
                self.assertEqual(
                    str(caught.exception),
                    f"invalid instruction ID: expected string, got {type(identity).__name__}",
                )
                counts = validate_support(self.catalog, support, REPO_ROOT)
                self.assertEqual(counts["decode"]["missing"], 2)

    def test_coverage_cli_reports_output_and_check_io_errors(self) -> None:
        from contextlib import redirect_stdout, redirect_stderr
        from io import StringIO
        from unittest.mock import patch
        from tools.isa.spirv_coverage import main as coverage_main

        root = Path(self.temp.name)
        catalog_path = root / "catalog.json"
        support_path = root / "support.json"
        catalog_path.write_bytes(canonical_json_bytes(self.catalog))
        support_path.write_bytes(canonical_json_bytes(empty_support(str(self.source["grammar_sha256"]))))
        base = ["--catalog", str(catalog_path), "--support", str(support_path),
                "--repo-root", str(REPO_ROOT)]
        blocker = root / "not-a-directory"
        blocker.write_bytes(b"untouched")
        directory = root / "directory"
        directory.mkdir()
        target = root / "summary.md"

        def run(flag: str, path: Path, expected: int) -> None:
            out, err = StringIO(), StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                result = coverage_main(base + [flag, str(path)])
            self.assertEqual(result, expected, err.getvalue())
            if expected:
                self.assertEqual(out.getvalue(), "")
                self.assertTrue(err.getvalue().startswith("error:"), err.getvalue())
            else:
                self.assertIn("Validated", out.getvalue())
                self.assertEqual(err.getvalue(), "")

        run("--output", target, 0)
        saved = target.read_bytes()
        run("--output", directory, 2)
        run("--output", blocker / "child", 2)
        with patch("tools.isa.spirv_coverage.open", side_effect=PermissionError("injected check read failure"), create=True):
            run("--check", target, 2)
        self.assertEqual(target.read_bytes(), saved)
        self.assertEqual(blocker.read_bytes(), b"untouched")
        run("--check", target, 0)
        new_target = root / "new" / "summary.md"
        run("--output", new_target, 0)
        run("--check", new_target, 0)
        self.assertEqual(new_target.read_bytes(), saved)

    def test_coverage_alias_resolution_errors_are_reported(self) -> None:
        from unittest.mock import patch
        from tools.isa.spirv_coverage import reject_output_alias

        root = Path(self.temp.name)
        target = root / "resolve-summary.md"
        sources = (root / "resolve-catalog.json", root / "resolve-support.json")
        for source in sources:
            source.write_bytes(b"preserve")
        resolve = Path.resolve
        for failed in (target, *sources):
            for error_type in (RuntimeError, OSError, ValueError):
                error = error_type("injected resolution failure\n" + "x" * 10000)

                def resolve_one(path, *args, **kwargs):
                    if path == failed:
                        raise error
                    return resolve(path, *args, **kwargs)

                with self.subTest(path=failed.name, error_type=error_type.__name__):
                    with patch.object(Path, "resolve", resolve_one):
                        with self.assertRaises(SpirvFormatError) as caught:
                            reject_output_alias(target, sources)
                        kind = "output" if failed == target else "input"
                        self.assertEqual(
                            str(caught.exception),
                            f"SPIR-V coverage {kind} path cannot be resolved",
                        )
                        self.assertIs(caught.exception.__cause__, error)
                    reject_output_alias(target, sources)
                    self.assertFalse(target.exists())
                    for source in sources:
                        self.assertEqual(source.read_bytes(), b"preserve")
        for source in sources:
            with self.assertRaisesRegex(SpirvFormatError, "output aliases input"):
                reject_output_alias(source, sources)

    def test_coverage_cli_reports_repository_root_resolution_errors(self) -> None:
        from contextlib import redirect_stdout, redirect_stderr
        from io import StringIO
        from unittest.mock import patch
        from tools.isa.spirv_coverage import main as coverage_main

        root = Path(self.temp.name)
        catalog_path = root / "root-catalog.json"
        support_path = root / "root-support.json"
        catalog_path.write_bytes(canonical_json_bytes(self.catalog))
        support_path.write_bytes(canonical_json_bytes(empty_support(str(self.source["grammar_sha256"]))))
        originals = {path: path.read_bytes() for path in (catalog_path, support_path)}
        repo_root = root / "repo"
        repo_root.mkdir()
        base = ["--catalog", str(catalog_path), "--support", str(support_path),
                "--repo-root", str(repo_root)]
        summary = root / "root-summary.md"
        resolve = Path.resolve

        def resolve_one(path, *args, **kwargs):
            if path == repo_root:
                raise error_type("injected resolution failure\n" + "x" * 10000)
            return resolve(path, *args, **kwargs)

        def run(flag, expected):
            out, err = StringIO(), StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                result = coverage_main(base + [flag, str(summary)])
            self.assertEqual(result, expected, err.getvalue())
            if expected:
                self.assertEqual(out.getvalue(), "")
                self.assertEqual(err.getvalue(),
                                 "error: SPIR-V coverage repository root cannot be resolved\n")
            else:
                self.assertIn("Validated", out.getvalue())
                self.assertEqual(err.getvalue(), "")
            for source, original in originals.items():
                self.assertEqual(source.read_bytes(), original)

        for error_type in (RuntimeError, OSError, ValueError):
            with self.subTest(error_type=error_type.__name__):
                summary.unlink(missing_ok=True)
                with patch.object(Path, "resolve", resolve_one):
                    run("--output", 2)
                    self.assertFalse(summary.exists())
                run("--output", 0)
                rendered = summary.read_bytes()
                with patch.object(Path, "resolve", resolve_one):
                    run("--output", 2)
                    run("--check", 2)
                    self.assertEqual(summary.read_bytes(), rendered)
                run("--check", 0)
                self.assertEqual(summary.read_bytes(), rendered)

    def test_coverage_cli_resolves_default_cwd_only_when_needed(self) -> None:
        from contextlib import redirect_stdout, redirect_stderr
        from io import StringIO
        from unittest.mock import patch
        from tools.isa.spirv_coverage import main as coverage_main

        root = Path(self.temp.name)
        catalog_path = root / "cwd-catalog.json"
        support_path = root / "cwd-support.json"
        catalog_path.write_bytes(canonical_json_bytes(self.catalog))
        support_path.write_bytes(canonical_json_bytes(empty_support(str(self.source["grammar_sha256"]))))
        originals = {path: path.read_bytes() for path in (catalog_path, support_path)}
        summary = root / "cwd-summary.md"
        base = ["--catalog", str(catalog_path), "--support", str(support_path)]
        explicit = base + ["--repo-root", str(root)]

        def run(args, flag, expected):
            out, err = StringIO(), StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                result = coverage_main(args + [flag, str(summary)])
            self.assertEqual(result, expected, err.getvalue())
            if expected:
                self.assertEqual(out.getvalue(), "")
                self.assertEqual(err.getvalue(), "error: SPIR-V coverage repository root cannot be resolved\n")
            else:
                self.assertIn("Validated", out.getvalue())
                self.assertEqual(err.getvalue(), "")
            for path, original in originals.items():
                self.assertEqual(path.read_bytes(), original)

        for error_type in (RuntimeError, OSError, ValueError):
            with self.subTest(error_type=error_type.__name__):
                summary.unlink(missing_ok=True)
                with patch.object(Path, "cwd", side_effect=error_type("injected cwd fault\n" + "x" * 10000)) as cwd:
                    run(base, "--output", 2)
                    self.assertFalse(summary.exists())
                    cwd.reset_mock()
                    run(explicit, "--output", 0)
                    cwd.assert_not_called()
                    rendered = summary.read_bytes()
                    run(base, "--output", 2)
                    run(base, "--check", 2)
                    self.assertEqual(summary.read_bytes(), rendered)
                    cwd.reset_mock()
                    run(explicit, "--check", 0)
                    cwd.assert_not_called()
                with patch.object(Path, "cwd", return_value=root):
                    run(base, "--check", 0)
                self.assertEqual(summary.read_bytes(), rendered)

    def test_coverage_alias_identity_errors_are_reported(self) -> None:
        from unittest.mock import patch
        from tools.isa.spirv_coverage import reject_output_alias

        root = Path(self.temp.name)
        target = root / "identity-summary.md"
        sources = (root / "identity-catalog.json", root / "identity-support.json")
        target.write_bytes(b"summary")
        for source in sources:
            source.write_bytes(b"input")
        for method in ("exists", "samefile"):
            original = getattr(Path, method)
            for error_type in (OSError, ValueError, RuntimeError):
                error = error_type("identity fault\n" + "x" * 10000)

                def fail(path, *args, **kwargs):
                    if path == target:
                        raise error
                    return original(path, *args, **kwargs)

                with self.subTest(method=method, error=error_type.__name__):
                    with patch.object(Path, method, fail):
                        with self.assertRaises(SpirvFormatError) as caught:
                            reject_output_alias(target, sources)
                        self.assertEqual(
                            str(caught.exception),
                            "SPIR-V coverage output/input identity cannot be checked",
                        )
                        self.assertIs(caught.exception.__cause__, error)
                    reject_output_alias(target, sources)
                    self.assertEqual(target.read_bytes(), b"summary")
                    for source in sources:
                        self.assertEqual(source.read_bytes(), b"input")
        for source in sources:
            with self.assertRaisesRegex(SpirvFormatError, "output aliases input"):
                reject_output_alias(source, sources)

    def test_coverage_cli_preserves_catalog_and_support_output_aliases(self) -> None:
        import os
        from contextlib import redirect_stdout, redirect_stderr
        from io import StringIO
        from tools.isa.spirv_coverage import main as coverage_main

        root = Path(self.temp.name)
        catalog_path = root / "alias-catalog.json"
        support_path = root / "alias-support.json"
        catalog_path.write_bytes(canonical_json_bytes(self.catalog))
        support_path.write_bytes(canonical_json_bytes(empty_support(str(self.source["grammar_sha256"]))))
        originals = {path: path.read_bytes() for path in (catalog_path, support_path)}
        base = ["--catalog", str(catalog_path), "--support", str(support_path),
                "--repo-root", str(REPO_ROOT)]

        def run(target: Path, expected: int) -> None:
            out, err = StringIO(), StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                result = coverage_main(base + ["--output", str(target)])
            self.assertEqual(result, expected, err.getvalue())
            if expected:
                self.assertEqual(out.getvalue(), "")
                self.assertIn("output aliases input", err.getvalue())
            else:
                self.assertIn("Validated", out.getvalue())
                self.assertEqual(err.getvalue(), "")
            for source, original in originals.items():
                self.assertEqual(source.read_bytes(), original)

        for source in originals:
            with self.subTest(source=source, kind="direct"):
                run(source, 2)
            for kind, create in (("hardlink", os.link), ("symlink", os.symlink)):
                target = root / (source.stem + "-" + kind)
                try:
                    create(source, target)
                except (OSError, NotImplementedError):
                    # Some platforms/filesystems do not permit creating links.
                    continue
                with self.subTest(source=source, kind=kind):
                    run(target, 2)
                    self.assertTrue(target.samefile(source))
        summary = root / "alias-summary" / "summary.md"
        run(summary, 0)
        rendered = summary.read_bytes()
        run(summary, 0)
        self.assertEqual(summary.read_bytes(), rendered)

    def test_coverage_cli_rejects_nonregular_output_paths(self) -> None:
        import os
        import stat
        import subprocess
        import sys

        root = Path(self.temp.name)
        catalog_path = root / "regular-catalog.json"
        support_path = root / "regular-support.json"
        catalog_path.write_bytes(canonical_json_bytes(self.catalog))
        support_path.write_bytes(canonical_json_bytes(empty_support(str(self.source["grammar_sha256"]))))
        originals = {path: path.read_bytes() for path in (catalog_path, support_path)}
        args = [sys.executable, str(REPO_ROOT / "tools/isa/spirv_coverage.py"),
                "--catalog", str(catalog_path), "--support", str(support_path),
                "--repo-root", str(REPO_ROOT), "--output"]
        directory = root / "output-directory"
        directory.mkdir()
        marker = directory / "marker"
        marker.write_bytes(b"preserve")
        targets = [directory]
        if hasattr(os, "mkfifo"):
            fifo = root / "output-fifo"
            os.mkfifo(fifo)
            targets.append(fifo)
        missing = root / "missing-output"
        for name, destination in (("dangling-output", missing), ("loop-output", root / "loop-output")):
            link = root / name
            try:
                link.symlink_to(destination)
            except (OSError, NotImplementedError):
                continue
            targets.append(link)
        for target in targets:
            with self.subTest(target=target.name):
                result = subprocess.run(args + [str(target)], capture_output=True, timeout=15)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(b"output must be a regular file", result.stderr)
                self.assertEqual(result.stdout, b"")
                if target.is_symlink():
                    self.assertTrue(target.is_symlink())
                elif target != directory:
                    self.assertTrue(stat.S_ISFIFO(target.stat().st_mode))
        self.assertFalse(missing.exists())
        self.assertEqual(marker.read_bytes(), b"preserve")
        for path, original in originals.items():
            self.assertEqual(path.read_bytes(), original)
        output = root / "regular-output.md"
        result = subprocess.run(args + [str(output)], capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = output.read_bytes()
        output.write_bytes(b"stale")
        result = subprocess.run(args + [str(output)], capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(output.read_bytes(), expected)

    def test_coverage_invalid_state_diagnostic_is_bounded(self) -> None:
        stages = ("decode", "validation", "semantics", "translation", "verification")
        cases = [("ordinary-invalid", repr("ordinary-invalid")), ("", "''")]
        for char in ("a", "\n", "\U000e0001", "😀"):
            for size in (63, 64, 65, 200):
                value = char * size
                expected = repr(value[:64])
                if size > 64:
                    expected += f"... ({size} characters)"
                cases.append((value, expected))
        cases.extend((value, f"<{type(value).__name__}>") for value in (
            None, True, 1, 1.5, ["x" * 10000], {"secret": "x" * 10000},
        ))
        support = empty_support(str(self.source["grammar_sha256"]))
        claim = {stage: missing_stage() for stage in stages}
        support["forms"] = {"spirv:opcode:5": claim}
        baseline = validate_support(self.catalog, support, REPO_ROOT)
        for stage in stages:
            for index, (value, expected) in enumerate(cases):
                with self.subTest(stage=stage, case=index):
                    claim[stage] = {"state": value, "evidence": None}
                    try:
                        with self.assertRaises(SpirvFormatError) as caught:
                            validate_support(self.catalog, support, REPO_ROOT)
                        self.assertEqual(str(caught.exception),
                                         f"spirv:opcode:5.{stage}: invalid state {expected}")
                        self.assertTrue(str(caught.exception).isprintable())
                        str(caught.exception).encode("utf-8")
                    finally:
                        claim[stage] = missing_stage()
                    self.assertEqual(validate_support(self.catalog, support, REPO_ROOT), baseline)

    def test_coverage_unexpected_field_diagnostics_are_bounded(self) -> None:
        stages = ("decode", "validation", "semantics", "translation", "verification")
        names = [f"{index:02d}-" + char * 200 for index, char in enumerate(("\n", "a", "\U000e0001", "😀") * 3)]
        labels = []
        for name in names[:8]:
            prefix = name[:64]
            labels.append((prefix if prefix.isprintable() else repr(prefix)) + f"... ({len(name)} characters)")
        labels.append("... (4 more fields)")
        support = empty_support(str(self.source["grammar_sha256"]))
        claim = {stage: missing_stage() for stage in stages}
        support["forms"] = {"spirv:opcode:5": claim}
        baseline = validate_support(self.catalog, support, REPO_ROOT)
        for target, where, prefix in (
            (support, "support overlay", "support overlay has unexpected fields: "),
            (claim, "spirv:opcode:5", "spirv:opcode:5: unexpected support fields: "),
            *((claim[stage], f"spirv:opcode:5.{stage}", f"spirv:opcode:5.{stage}: unexpected fields: ")
              for stage in stages),
        ):
            cases = [
                (names, prefix + ", ".join(labels)),
                (list(reversed(names)), prefix + ", ".join(labels)),
                (names[::2] + names[1::2], prefix + ", ".join(labels)),
                (["ordinary"], prefix + "ordinary"),
                ([""], prefix + "''"),
                ([0, "x"], where + " must contain only string keys"),
                ([None], where + " must contain only string keys"),
            ]
            for index, (keys, expected) in enumerate(cases):
                with self.subTest(where=where, case=index):
                    target.update(dict.fromkeys(keys))
                    try:
                        with self.assertRaises(SpirvFormatError) as caught:
                            validate_support(self.catalog, support, REPO_ROOT)
                        self.assertEqual(str(caught.exception), expected)
                        self.assertTrue(str(caught.exception).isprintable())
                        str(caught.exception).encode("utf-8")
                    finally:
                        for key in keys:
                            del target[key]
                    self.assertEqual(validate_support(self.catalog, support, REPO_ROOT), baseline)

    def test_unknown_opcode_claim_is_rejected(self) -> None:
        support = empty_support(str(self.source["grammar_sha256"]))
        support["forms"] = {"spirv:opcode:999": {}}
        with self.assertRaisesRegex(SpirvFormatError, "unknown instruction IDs"):
            validate_support(self.catalog, support, REPO_ROOT)

    def test_unknown_instruction_id_diagnostics_are_bounded(self) -> None:
        names = [f"{index:02d}-" + char * 200 for index, char in enumerate(("\n", "a", "\U000e0001", "😀") * 3)]

        def render(value: str) -> str:
            prefix = value[:64]
            return (prefix if prefix.isprintable() else repr(prefix)) + f"... ({len(value)} characters)"

        expected = "support overlay references unknown instruction IDs: " + ", ".join(
            [*(render(name) for name in names[:8]), "... (4 more IDs)"]
        )
        known = self.catalog["instructions"][0]["id"]
        for order in (names, list(reversed(names)), names[::2] + names[1::2]):
            support = empty_support(str(self.source["grammar_sha256"]))
            support["forms"] = dict.fromkeys([*order, known], {})
            with self.subTest(order=order[0][:3]):
                with self.assertRaises(SpirvFormatError) as caught:
                    validate_support(self.catalog, support, REPO_ROOT)
                self.assertEqual(str(caught.exception), expected)
                self.assertTrue(str(caught.exception).isprintable())
                str(caught.exception).encode("utf-8")

        for bad in (0, None, ("a",)):
            support = empty_support(str(self.source["grammar_sha256"]))
            support["forms"] = {known: {}, bad: {}}
            with self.subTest(bad=bad):
                with self.assertRaisesRegex(SpirvFormatError, "only string instruction IDs"):
                    validate_support(self.catalog, support, REPO_ROOT)

        support = empty_support(str(self.source["grammar_sha256"]))
        support["forms"] = {"spirv:opcode:999": {}}
        with self.assertRaisesRegex(SpirvFormatError, "unknown instruction IDs: spirv:opcode:999$"):
            validate_support(self.catalog, support, REPO_ROOT)
        validate_support(self.catalog, empty_support(str(self.source["grammar_sha256"])), REPO_ROOT)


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

    def test_coverage_stage_dependency_matrix(self) -> None:
        from itertools import product

        stages = ("decode", "validation", "semantics", "translation", "verification")
        states = ("missing", "partial", "implemented_unverified", "verified", "unsupported_by_design")
        implemented = set(states[1:4])
        stage_claims = {
            "missing": {"state": "missing", "evidence": []},
            "partial": {"state": "partial", "evidence": ["command:fixture"]},
            "implemented_unverified": {"state": "implemented_unverified", "evidence": ["command:fixture"]},
            "verified": {"state": "verified", "evidence": ["hardware:synthetic fixture"]},
            "unsupported_by_design": {"state": "unsupported_by_design", "evidence": [], "rationale": "fixture"},
        }
        support = empty_support(str(self.source["grammar_sha256"]))
        total = len(self.catalog["instructions"])
        accepted = rejected = 0
        for combination in product(states, repeat=5):
            with self.subTest(states=combination):
                decode, validation, semantics, translation, verification = combination
                support["forms"] = {"spirv:opcode:5": {
                    stage: stage_claims[state] for stage, state in zip(stages, combination)
                }}
                if validation in implemented and decode not in implemented:
                    reason = "validation cannot be implemented without decoding"
                elif translation in implemented and not {decode, validation, semantics} <= implemented:
                    reason = "translation requires decode, validation, and semantics"
                elif verification == "verified" and combination[:4] != ("verified",) * 4:
                    reason = "full verification requires every preceding stage to be verified"
                else:
                    reason = None
                if reason:
                    with self.assertRaises(SpirvFormatError) as caught:
                        validate_support(self.catalog, support, REPO_ROOT)
                    self.assertEqual(str(caught.exception), "spirv:opcode:5: " + reason)
                    rejected += 1
                else:
                    counts = validate_support(self.catalog, support, REPO_ROOT)
                    for stage, selected in zip(stages, combination):
                        self.assertEqual(sum(counts[stage].values()), total)
                        for state in states:
                            expected = (total - 1 if state == "missing" else 0) + int(state == selected)
                            self.assertEqual(counts[stage][state], expected)
                    accepted += 1
        self.assertEqual(accepted + rejected, 3125)
        self.assertGreater(accepted, 0)
        self.assertGreater(rejected, 0)
        support["forms"] = {}
        counts = validate_support(self.catalog, support, REPO_ROOT)
        for stage in stages:
            self.assertEqual(dict(counts[stage]), {"missing": total})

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

    def test_evidence_requires_nonempty_detail(self) -> None:
        for kind in ("hardware", "command", "external", "test", "code"):
            for detail in ("", " ", "\t", "\u2003"):
                support = empty_support(str(self.source["grammar_sha256"]))
                support["forms"] = {"spirv:opcode:5": {
                    **{stage: missing_stage() for stage in
                       ("validation", "semantics", "translation", "verification")},
                    "decode": {"state": "verified" if kind == "hardware" else "partial",
                               "evidence": [kind + ":" + detail]},
                }}
                with self.subTest(kind=kind, detail=repr(detail)):
                    with self.assertRaisesRegex(SpirvFormatError, "evidence detail must not be empty"):
                        validate_support(self.catalog, support, REPO_ROOT)
        for kind, detail in (("hardware", "board log"), ("command", "python test.py"),
                             ("external", "https://example.org"),
                             ("test", "tests/isa/test_spirv_import.py::fixture"),
                             ("code", "tools/isa/spirv_model.py")):
            support = empty_support(str(self.source["grammar_sha256"]))
            state = "verified" if kind == "hardware" else "partial"
            support["forms"] = {"spirv:opcode:5": {
                **{stage: missing_stage() for stage in
                   ("validation", "semantics", "translation", "verification")},
                "decode": {"state": state, "evidence": [kind + ":" + detail]},
            }}
            with self.subTest(kind=kind):
                counts = validate_support(self.catalog, support, REPO_ROOT)
                self.assertEqual(counts["decode"][state], 1)

    def test_evidence_path_diagnostics_are_bounded(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            (root / "valid.txt").write_text("evidence", encoding="utf-8")
            cases = [("missing.txt", "does not exist"),
                     ("../outside.txt", "escapes the repository")]
            for size in (63, 64, 65, 200):
                name = "x" * size
                cases.extend([(name, "does not exist"),
                              ("../" + name, "escapes the repository"),
                              (str(root / name), "does not exist")])
            cases.append((str(root / ("x\n" + "y" * 200)), "does not exist"))
            support = empty_support(str(self.source["grammar_sha256"]))
            claim = {stage: missing_stage() for stage in
                     ("validation", "semantics", "translation", "verification")}
            support["forms"] = {"spirv:opcode:5": claim}
            for kind in ("test", "code"):
                for relative, reason in cases:
                    with self.subTest(kind=kind, path_length=len(relative), reason=reason):
                        prefix = relative[:64]
                        label = prefix if prefix.isprintable() else repr(prefix)
                        if len(relative) > 64:
                            label += f"... ({len(relative)} characters)"
                        claim["decode"] = {"state": "partial",
                                           "evidence": [kind + ":" + relative + "::fixture"]}
                        with self.assertRaises(SpirvFormatError) as caught:
                            validate_support(self.catalog, support, root)
                        message = str(caught.exception)
                        self.assertEqual(message, f"spirv:opcode:5.decode: evidence path {reason}: {label}")
                        self.assertTrue(message.isprintable())
                        message.encode("utf-8")
                claim["decode"] = {"state": "partial", "evidence": [kind + ":valid.txt"]}
                counts = validate_support(self.catalog, support, root)
                self.assertEqual(counts["decode"]["partial"], 1)

    def test_evidence_path_resolution_errors_are_bounded(self) -> None:
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            (root / "valid.txt").write_text("evidence", encoding="utf-8")
            support = empty_support(str(self.source["grammar_sha256"]))
            claim = {stage: missing_stage() for stage in
                     ("validation", "semantics", "translation", "verification")}
            support["forms"] = {"spirv:opcode:5": claim}
            relative = "x\n" + "y" * 200
            label = repr(relative[:64]) + f"... ({len(relative)} characters)"
            for kind in ("test", "code"):
                claim["decode"] = {"state": "partial", "evidence": [kind + ":" + relative]}
                for method in ("resolve", "is_file"):
                    for error_type in (OSError, ValueError, RuntimeError):
                        with self.subTest(kind=kind, method=method, error=error_type):
                            with patch.object(Path, method, side_effect=error_type("raw\n" * 1000)):
                                with self.assertRaises(SpirvFormatError) as caught:
                                    validate_support(self.catalog, support, root)
                            self.assertEqual(str(caught.exception),
                                             f"spirv:opcode:5.decode: evidence path cannot be resolved: {label}")
                            self.assertTrue(str(caught.exception).isprintable())
                claim["decode"]["evidence"] = [kind + ":a\x00b"]
                with self.assertRaises(SpirvFormatError) as caught:
                    validate_support(self.catalog, support, root)
                self.assertEqual(str(caught.exception),
                                 "spirv:opcode:5.decode: evidence path cannot be resolved: " + repr("a\x00b"))
                claim["decode"]["evidence"] = [kind + ":valid.txt"]
                self.assertEqual(validate_support(self.catalog, support, root)["decode"]["partial"], 1)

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


class SpirvRegularJsonTests(unittest.TestCase):
    def test_regular_json_and_nonregular_inputs(self) -> None:
        import os
        from tools.isa.spirv_model import load_json

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("catalog", "support"):
                path = root / name
                path.write_bytes(b'{"valid":true}')
                self.assertEqual(load_json(path), {"valid": True})
                link = root / (name + "-link")
                try:
                    link.symlink_to(path)
                except (OSError, NotImplementedError):
                    pass
                else:
                    self.assertEqual(load_json(link), {"valid": True})
                with self.assertRaisesRegex(SpirvFormatError, "expected a regular JSON file"):
                    load_json(root)
                if hasattr(os, "mkfifo"):
                    fifo = root / (name + "-fifo")
                    os.mkfifo(fifo)
                    # A regression must fail within a bounded time, not block CI.
                    import subprocess
                    result = subprocess.run(
                        [sys.executable, "-c",
                         "from pathlib import Path; from tools.isa.spirv_model import load_json; "
                         "import sys; load_json(Path(sys.argv[1]))", str(fifo)],
                        cwd=REPO_ROOT, capture_output=True, timeout=10,
                    )
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(b"expected a regular JSON file", result.stderr)
                self.assertEqual(load_json(path), {"valid": True})

    @unittest.skipUnless(sys.platform != "win32", "POSIX FIFO replacement")
    def test_fifo_replacement_before_open(self) -> None:
        import os
        import stat
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            path.write_bytes(b'{"valid":true}')
            actual_open = os.open

            def swap(path_arg, flags):
                self.assertTrue(flags & os.O_NONBLOCK, "FIFO replacement requires a nonblocking open")
                path.unlink()
                os.mkfifo(path)
                return actual_open(path_arg, flags)

            with patch.object(os, "open", swap):
                with self.assertRaisesRegex(SpirvFormatError, "expected a regular JSON file"):
                    load_json(path)
            self.assertTrue(stat.S_ISFIFO(path.stat().st_mode))
            path.unlink()
            path.write_bytes(b'{"valid":true}')
            self.assertEqual(load_json(path), {"valid": True})


    def test_json_descriptor_cleanup_preserves_primary_diagnostic(self) -> None:
        import errno
        import os
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "grammar.json"
            data = b'{"valid": true}'
            path.write_bytes(data)
            actual_close, actual_fstat = os.close, os.fstat
            for kind in ("read", "format", "close", "clean"):
                with self.subTest(kind=kind):
                    closed = []

                    def close(fd):
                        actual_close(fd)
                        closed.append(fd)
                        if kind != "clean":
                            raise OSError(errno.EIO, "synthetic close failure")

                    def fstat(fd):
                        if kind == "read":
                            raise OSError(errno.EIO, "synthetic read failure")
                        if kind == "format":
                            raise SpirvFormatError("synthetic format failure")
                        return actual_fstat(fd)

                    with patch("tools.isa.spirv_model.os.close", side_effect=close), patch(
                        "tools.isa.spirv_model.os.fstat", side_effect=fstat
                    ):
                        if kind == "clean":
                            self.assertEqual(load_json(path), {"valid": True})
                        else:
                            with self.assertRaises(SpirvFormatError) as failure:
                                load_json(path)
                            message = str(failure.exception)
                            self.assertIn("synthetic close failure", message)
                            if kind in ("read", "format"):
                                self.assertIn(f"synthetic {kind} failure", message)
                                self.assertIn("JSON descriptor cleanup failed", message)
                                self.assertIsNotNone(failure.exception.__cause__)
                            else:
                                self.assertNotIn("JSON descriptor cleanup failed", message)
                    self.assertEqual(len(closed), 1)
                    with self.assertRaises(OSError) as invalid:
                        actual_fstat(closed[0])
                    self.assertEqual(invalid.exception.errno, errno.EBADF)
                    self.assertEqual(path.read_bytes(), data)
                    self.assertEqual(load_json(path), {"valid": True})

    def test_json_descriptor_cleanup_on_failure_and_recovery(self) -> None:
        import errno
        import os
        from unittest.mock import patch
        from tools.isa.spirv_model import load_json

        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "catalog.json"
            path.write_bytes(b'{"valid":true}')
            actual_open, actual_close = os.open, os.close
            for stage in ("fstat", "fdopen", "parse", "success"):
                with self.subTest(stage=stage):
                    opened, closed = [], []

                    def tracked_open(*args, **kwargs):
                        fd = actual_open(*args, **kwargs)
                        opened.append(fd)
                        return fd

                    def tracked_close(fd):
                        actual_close(fd)
                        closed.append(fd)

                    path.write_bytes(b'{"x":1,"x":2}' if stage == "parse" else b'{"valid":true}')
                    with patch.object(os, "open", tracked_open), patch.object(os, "close", tracked_close):
                        if stage in ("fstat", "fdopen"):
                            with patch.object(os, stage, side_effect=OSError(errno.EIO, "injected failure")):
                                with self.assertRaisesRegex(SpirvFormatError, "cannot read .*injected failure"):
                                    load_json(path)
                        elif stage == "parse":
                            with self.assertRaisesRegex(SpirvFormatError, "duplicate JSON object key"):
                                load_json(path)
                        else:
                            self.assertEqual(load_json(path), {"valid": True})
                    self.assertEqual(len(opened), 1)
                    self.assertEqual(closed, opened)
                    with self.assertRaises(OSError) as error:
                        os.fstat(opened[0])
                    self.assertEqual(error.exception.errno, errno.EBADF)
                    path.write_bytes(b'{"valid":true}')
                    self.assertEqual(load_json(path), {"valid": True})



class JsonStreamCleanupTests(unittest.TestCase):
    def test_json_stream_entry_releases_descriptor(self) -> None:
        import os
        from unittest.mock import patch
        from tools.isa import spirv_model as model

        for dual in (False, True):
            for kind in (OSError, SpirvFormatError):
                with self.subTest(dual=dual, kind=kind), tempfile.TemporaryDirectory() as root:
                    path = Path(root) / "input.json"
                    original = b"{}  "
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    acquired, events = [], []
                    primary = kind("injected JSON entry failure")

                    class FailedEntry:
                        def __init__(self, fd, *args, **kwargs):
                            acquired.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)
                            events.append(("open", kwargs.get("closefd")))

                        def __enter__(self):
                            self.stream.close()
                            events.append(("enter", self.stream.closed))
                            raise primary

                        def read(self, count):
                            raise AssertionError("read after failed entry")

                        def __exit__(self, *args):
                            raise AssertionError("exit after failed entry")

                    def close_fd(fd):
                        events.append(("close", fd))
                        close(fd)
                        if dual:
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(os, "fdopen", side_effect=FailedEntry), patch.object(
                        os, "close", side_effect=close_fd
                    ):
                        with self.assertRaises(SpirvFormatError) as error:
                            model._read_json_bytes(path)
                    if dual or kind is OSError:
                        self.assertIs(error.exception.__cause__, primary)
                    else:
                        self.assertIs(error.exception, primary)
                    self.assertEqual("JSON descriptor cleanup failed" in str(error.exception), dual)
                    self.assertNotIn("JSON stream cleanup failed", str(error.exception))
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(events, [("open", False), ("enter", True), ("close", acquired[0])])
                    with self.assertRaises(OSError):
                        os.fstat(acquired[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(model._read_json_bytes(path), original)

    def test_json_stream_cleanup_preserves_primary(self) -> None:
        import os
        from unittest.mock import patch
        from tools.isa import spirv_model as model

        for mode in ("read", "short", "oversized", "reraise", "exit"):
            for dual in (False, True):
                with self.subTest(mode=mode, dual=dual), tempfile.TemporaryDirectory() as root:
                    path = Path(root) / "input.json"
                    original = b"{}  "
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    acquired, closed, exited = [], [], []
                    primary = OSError("injected read failure")

                    class Stream:
                        def __init__(self, fd, *args, **kwargs):
                            acquired.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def read(self, count):
                            if mode in ("read", "reraise"):
                                raise primary
                            if mode == "short":
                                return self.stream.read(2)
                            if mode == "oversized":
                                with path.open("ab") as writer:
                                    writer.write(b" ")
                            return self.stream.read(count)

                        def __exit__(self, exc_type, exc, tb):
                            exited.append(exc)
                            self.stream.close()
                            if mode == "reraise":
                                raise exc
                            raise OSError("injected stream cleanup failure")

                    def close_fd(fd):
                        closed.append(fd)
                        close(fd)
                        if dual:
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(model, "MAX_JSON_BYTES", len(original)):
                        with patch.object(os, "fdopen", side_effect=Stream), patch.object(
                            os, "close", side_effect=close_fd
                        ):
                            with self.assertRaises(SpirvFormatError) as error:
                                model._read_json_bytes(path)
                        combined = error.exception
                        if dual:
                            self.assertIn("JSON descriptor cleanup failed", str(combined))
                            combined = combined.__cause__
                        if mode in ("read", "short", "oversized"):
                            self.assertIn("JSON stream cleanup failed", str(combined))
                            self.assertIs(combined.__cause__, exited[0])
                            if mode == "read":
                                self.assertIs(combined.__cause__, primary)
                            elif mode == "short":
                                self.assertIn("incompletely read", str(combined.__cause__))
                            else:
                                self.assertIn("exceeds 4 bytes", str(combined.__cause__))
                        else:
                            self.assertNotIn("JSON stream cleanup failed", str(combined))
                            if mode == "reraise":
                                self.assertIs(combined if dual else combined.__cause__, primary)
                            else:
                                self.assertIsNone(exited[0])
                                self.assertIn("injected stream cleanup failure", str(combined))
                        self.assertEqual(len(acquired), 1)
                        self.assertEqual(closed, acquired)
                        with self.assertRaises(OSError):
                            os.fstat(acquired[0])
                        self.assertEqual(path.read_bytes(), original + (b" " if mode == "oversized" else b""))
                        path.write_bytes(original)
                        self.assertEqual(model._read_json_bytes(path), original)
                        self.assertEqual(model.load_json(path), {})

    def test_json_parser_runs_only_after_successful_descriptor_cleanup(self) -> None:
        import errno
        import os
        from unittest.mock import patch
        from tools.isa import spirv_model as model

        for payload, invalid in ((b'{"x":1}', False), (b'{"x":1,"x":2}', True)):
            for close_failure in (False, True):
                with self.subTest(invalid=invalid, close_failure=close_failure), tempfile.TemporaryDirectory() as root:
                    path = Path(root) / "input.json"
                    path.write_bytes(payload)
                    open_fd, close_fd, parse = os.open, os.close, model.parse_json_bytes
                    opened, closed = [], []

                    def track_open(*args, **kwargs):
                        fd = open_fd(*args, **kwargs)
                        opened.append(fd)
                        return fd

                    def track_close(fd):
                        close_fd(fd)
                        closed.append(fd)
                        if close_failure:
                            raise OSError(errno.EIO, "injected close failure")

                    def check_parse(data, source):
                        self.assertEqual(len(opened), 1)
                        self.assertEqual(closed, opened)
                        with self.assertRaises(OSError) as error:
                            os.fstat(opened[0])
                        self.assertEqual(error.exception.errno, errno.EBADF)
                        return parse(data, source)

                    with patch.object(os, "open", side_effect=track_open), patch.object(
                        os, "close", side_effect=track_close
                    ), patch.object(model, "parse_json_bytes", side_effect=check_parse) as parser:
                        if close_failure:
                            with self.assertRaisesRegex(model.SpirvFormatError, "injected close failure"):
                                model.load_json(path)
                            parser.assert_not_called()
                        else:
                            if invalid:
                                with self.assertRaisesRegex(model.SpirvFormatError, "duplicate JSON object key"):
                                    model.load_json(path)
                            else:
                                self.assertEqual(model.load_json(path), {"x": 1})
                            parser.assert_called_once_with(payload, str(path))
                    self.assertEqual(len(opened), 1)
                    self.assertEqual(closed, opened)
                    with self.assertRaises(OSError) as error:
                        os.fstat(opened[0])
                    self.assertEqual(error.exception.errno, errno.EBADF)
                    self.assertEqual(path.read_bytes(), payload)
                    path.write_bytes(b'{"x":1}')
                    self.assertEqual(model.load_json(path), {"x": 1})

    def test_json_metadata_drift_never_reaches_parser(self) -> None:
        import errno
        import os
        from types import SimpleNamespace
        from unittest.mock import patch
        from tools.isa import spirv_model as model

        fields = ("st_mode", "st_dev", "st_ino", "st_size", "st_mtime_ns", "st_ctime_ns")
        for phase in ("opened", "finished", "pathname"):
            for field in fields:
                with self.subTest(phase=phase, field=field), tempfile.TemporaryDirectory() as root:
                    path = Path(root) / "input.json"
                    payload = b'{"x":1}'
                    path.write_bytes(payload)
                    real_stat, real_fstat, real_close = Path.stat, os.fstat, os.close
                    path_calls, fd_calls, closed = [], [], []

                    def drift(info):
                        values = {name: getattr(info, name) for name in fields}
                        values[field] += 1
                        return SimpleNamespace(**values)

                    def stat_path(target, *args, **kwargs):
                        info = real_stat(target, *args, **kwargs)
                        if target == path:
                            path_calls.append(target)
                            if phase == "pathname" and len(path_calls) == 2:
                                return drift(info)
                        return info

                    def fstat_fd(fd):
                        info = real_fstat(fd)
                        fd_calls.append(fd)
                        if (phase, len(fd_calls)) in (("opened", 1), ("finished", 2)):
                            return drift(info)
                        return info

                    def close_fd(fd):
                        real_close(fd)
                        closed.append(fd)

                    diagnostic = {"opened": "pathname changed before read", "finished": "file changed during read",
                                  "pathname": "pathname changed during read"}[phase]
                    with patch.object(Path, "stat", stat_path), patch.object(os, "fstat", fstat_fd), patch.object(
                        os, "close", close_fd
                    ), patch.object(model, "parse_json_bytes", wraps=model.parse_json_bytes) as parser:
                        with self.assertRaisesRegex(model.SpirvFormatError, diagnostic):
                            model.load_json(path)
                        parser.assert_not_called()
                    self.assertEqual(len(path_calls), 2 if phase == "pathname" else 1)
                    self.assertEqual(len(fd_calls), 1 if phase == "opened" else 2)
                    self.assertEqual(closed, [fd_calls[0]])
                    self.assertTrue(all(fd == closed[0] for fd in fd_calls))
                    with self.assertRaises(OSError) as error:
                        real_fstat(closed[0])
                    self.assertEqual(error.exception.errno, errno.EBADF)
                    self.assertEqual(path.read_bytes(), payload)
                    self.assertEqual(model.load_json(path), {"x": 1})


    def test_json_acquisition_failure_never_reads_or_closes(self) -> None:
        import errno
        import os
        from unittest.mock import patch
        from tools.isa import spirv_model as model

        for phase in ("stat", "open"):
            for code in (errno.ENOENT, errno.EACCES, errno.EIO):
                with self.subTest(phase=phase, code=code), tempfile.TemporaryDirectory() as root:
                    path = Path(root) / "input.json"
                    payload = b'{"x":1}'
                    path.write_bytes(payload)
                    primary = OSError(code, "injected acquisition failure")
                    real_stat = Path.stat
                    calls = []

                    def stat_path(target, *args, **kwargs):
                        if target == path:
                            calls.append("stat")
                            if phase == "stat":
                                raise primary
                        return real_stat(target, *args, **kwargs)

                    def open_path(target, flags):
                        self.assertEqual(target, path)
                        calls.append("open")
                        raise primary

                    with patch.object(Path, "stat", stat_path), patch.object(os, "open", open_path), patch.object(
                        os, "fstat"
                    ) as descriptor_stat, patch.object(os, "fdopen") as stream_open, patch.object(
                        os, "close"
                    ) as close, patch.object(model, "parse_json_bytes") as parser:
                        with self.assertRaisesRegex(model.SpirvFormatError, "cannot read .*injected acquisition failure") as error:
                            model.load_json(path)
                        self.assertIs(error.exception.__cause__, primary)
                        descriptor_stat.assert_not_called()
                        stream_open.assert_not_called()
                        close.assert_not_called()
                        parser.assert_not_called()
                    self.assertEqual(calls, ["stat"] if phase == "stat" else ["stat", "open"])
                    self.assertEqual(path.read_bytes(), payload)
                    self.assertEqual(model.load_json(path), {"x": 1})


    def test_json_late_snapshot_failure_preserves_primary(self) -> None:
        import errno
        import os
        from unittest.mock import patch
        from tools.isa import spirv_model as model

        for phase in ("finished", "pathname", "healthy"):
            for dual in (False, True):
                with self.subTest(phase=phase, dual=dual), tempfile.TemporaryDirectory() as root:
                    path = Path(root) / "input.json"
                    payload = b'{"x":1}'
                    path.write_bytes(payload)
                    primary = OSError(errno.EIO, "injected late snapshot failure")
                    cleanup = OSError(errno.EIO, "injected descriptor cleanup failure")
                    real_stat, real_fstat, real_close = Path.stat, os.fstat, os.close
                    real_parse = model.parse_json_bytes
                    path_calls, fd_calls, closed = [], [], []

                    def stat_path(target, *args, **kwargs):
                        if target == path:
                            path_calls.append(target)
                            if phase == "pathname" and len(path_calls) == 2:
                                raise primary
                        return real_stat(target, *args, **kwargs)

                    def fstat_fd(fd):
                        fd_calls.append(fd)
                        if phase == "finished" and len(fd_calls) == 2:
                            raise primary
                        return real_fstat(fd)

                    def close_fd(fd):
                        real_close(fd)
                        closed.append(fd)
                        if dual:
                            raise cleanup

                    def parse(data, source):
                        self.assertEqual(closed, [fd_calls[0]])
                        with self.assertRaises(OSError) as error:
                            real_fstat(closed[0])
                        self.assertEqual(error.exception.errno, errno.EBADF)
                        return real_parse(data, source)

                    with patch.object(Path, "stat", stat_path), patch.object(os, "fstat", fstat_fd), patch.object(
                        os, "close", close_fd
                    ), patch.object(model, "parse_json_bytes", side_effect=parse) as parser:
                        if phase == "healthy" and not dual:
                            self.assertEqual(model.load_json(path), {"x": 1})
                            parser.assert_called_once_with(payload, str(path))
                        else:
                            expected = cleanup if phase == "healthy" else primary
                            with self.assertRaisesRegex(model.SpirvFormatError, str(expected.strerror)) as error:
                                model.load_json(path)
                            self.assertIs(error.exception.__cause__, expected)
                            self.assertEqual("JSON descriptor cleanup failed" in str(error.exception), dual and phase != "healthy")
                            parser.assert_not_called()
                    self.assertEqual(len(path_calls), 1 if phase == "finished" else 2)
                    self.assertEqual(len(fd_calls), 2)
                    self.assertEqual(closed, [fd_calls[0]])
                    self.assertEqual(fd_calls[0], fd_calls[1])
                    with self.assertRaises(OSError) as error:
                        real_fstat(closed[0])
                    self.assertEqual(error.exception.errno, errno.EBADF)
                    self.assertEqual(path.read_bytes(), payload)
                    self.assertEqual(model.load_json(path), {"x": 1})


class CoverageSummaryComparisonTests(unittest.TestCase):
    def test_summary_comparison_is_bounded_and_read_only(self):
        from tools.isa.spirv_coverage import summary_matches

        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "summary.md"
            expected = b"generated summary\n"
            for data in (expected, expected[:-1], expected + b"x", b"x" + expected[1:]):
                with self.subTest(data=data):
                    target.write_bytes(data)
                    self.assertEqual(summary_matches(target, expected), data == expected)
                    self.assertEqual(target.read_bytes(), data)
            with target.open("wb") as stream:
                stream.write(expected)
                stream.truncate(128 * 1024 * 1024)
            self.assertFalse(summary_matches(target, expected))
            self.assertEqual(target.stat().st_size, 128 * 1024 * 1024)
            target.write_bytes(expected)
            self.assertTrue(summary_matches(target, expected))

    def test_summary_comparison_reads_at_most_expected_length_plus_one(self):
        from unittest.mock import MagicMock, patch
        from tools.isa.spirv_coverage import summary_matches

        expected = b"summary"
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "summary.md"
            target.write_bytes(expected)
            with target.open("rb") as real_stream:
                stream = MagicMock()
                stream.__enter__.return_value = stream
                stream.fileno.return_value = real_stream.fileno()
                stream.read.return_value = expected + b"x"
                with patch("tools.isa.spirv_coverage.open", return_value=stream, create=True):
                    self.assertFalse(summary_matches(target, expected))
                stream.read.assert_called_once_with(len(expected) + 1)
                stream.__exit__.assert_called_once()
            self.assertEqual(target.read_bytes(), expected)
            self.assertTrue(summary_matches(target, expected))

    @unittest.skipUnless(hasattr(__import__("os"), "mkfifo") and hasattr(__import__("os"), "O_NONBLOCK"), "POSIX FIFO required")
    def test_summary_comparison_refuses_fifo_without_reading(self):
        import os
        from tools.isa.spirv_coverage import summary_matches

        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "summary.md"
            os.mkfifo(target)
            self.assertFalse(summary_matches(target, b"summary"))
            self.assertTrue(target.is_fifo())

    @unittest.skipIf(sys.platform == "win32", "open-file replacement is POSIX-specific")
    def test_summary_comparison_refuses_mutation_or_replacement_after_read(self):
        from unittest.mock import MagicMock, patch
        from tools.isa.spirv_coverage import summary_matches

        expected = b"generated summary\n"
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / "summary.md"
            replacement = Path(directory) / "replacement.md"
            for mutation in ("append", "replace", "remove"):
                with self.subTest(mutation=mutation):
                    target.write_bytes(expected)
                    with target.open("rb") as real_stream:
                        stream = MagicMock()
                        stream.__enter__.return_value = stream
                        stream.fileno.return_value = real_stream.fileno()

                        def read(limit):
                            data = real_stream.read(limit)
                            if mutation == "append":
                                with target.open("ab") as writer:
                                    writer.write(b"x")
                            elif mutation == "replace":
                                replacement.write_bytes(expected)
                                replacement.replace(target)
                            else:
                                target.unlink()
                            return data

                        stream.read.side_effect = read
                        with patch("tools.isa.spirv_coverage.open", return_value=stream, create=True):
                            self.assertFalse(summary_matches(target, expected))
                        stream.read.assert_called_once_with(len(expected) + 1)
                        stream.__exit__.assert_called_once()
                    if mutation == "remove":
                        self.assertFalse(target.exists())
                    else:
                        self.assertEqual(target.read_bytes(), expected + (b"x" if mutation == "append" else b""))
                    target.write_bytes(expected)
                    self.assertTrue(summary_matches(target, expected))
            alias = Path(directory) / "alias.md"
            alias.symlink_to(target)
            self.assertTrue(summary_matches(alias, expected))
            self.assertTrue(alias.is_symlink())

    @unittest.skipIf(sys.platform == "win32", "symlink retarget requires POSIX fixture")
    def test_summary_comparison_rejects_retargeted_symlink_to_identical_bytes(self):
        from unittest.mock import MagicMock, patch
        from tools.isa.spirv_coverage import summary_matches

        expected = b"generated summary\n"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            original, replacement, alias = (root / name for name in ("original.md", "replacement.md", "summary.md"))
            original.write_bytes(expected)
            replacement.write_bytes(expected)
            alias.symlink_to(original)
            with original.open("rb") as real_stream:
                stream = MagicMock()
                stream.__enter__.return_value = stream
                stream.fileno.return_value = real_stream.fileno()

                def read(limit):
                    data = real_stream.read(limit)
                    alias.unlink()
                    alias.symlink_to(replacement)
                    return data

                stream.read.side_effect = read
                with patch("tools.isa.spirv_coverage.open", return_value=stream, create=True):
                    self.assertFalse(summary_matches(alias, expected))
                stream.read.assert_called_once_with(len(expected) + 1)
                stream.__exit__.assert_called_once()
            self.assertEqual(alias.resolve(), replacement)
            self.assertEqual(original.read_bytes(), expected)
            self.assertEqual(replacement.read_bytes(), expected)
            self.assertTrue(summary_matches(alias, expected))


if __name__ == "__main__":
    unittest.main()
