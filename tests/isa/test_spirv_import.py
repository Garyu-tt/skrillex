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

    def test_enumerant_alias_collision_escapes_kind_and_previous_id(self) -> None:
        for control in ("\n", "\r", "\x1b", "\t", "\x85", "\u2028"):
            raw = copy.deepcopy(self.raw)
            memory = next(item for item in raw["operand_kinds"] if item["kind"] == "MemoryAccess")
            memory["kind"] = "Memory" + control + "Access"
            memory["enumerants"][1]["aliases"] = ["None"]
            with self.subTest(control=repr(control)):
                with self.assertRaisesRegex(SpirvFormatError, "collides") as failure:
                    normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                diagnostic = str(failure.exception)
                self.assertNotIn(control, diagnostic)
                self.assertIn(repr(memory["kind"]), diagnostic)

    def test_unknown_capability_diagnostics_escape_names_and_location(self) -> None:
        for target in ("instruction", "enumerant"):
            for bad_location in (False, True):
                for name in ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00", "\t", "\x7f", "\u200b", "Ordinary", "日本語"):
                    raw = copy.deepcopy(self.raw)
                    if target == "instruction":
                        item = raw["instructions"][1]
                        if bad_location:
                            item["opname"] = "Op\nBad"
                        where = item["opname"] + ".capabilities"
                    else:
                        kind = next(item for item in raw["operand_kinds"] if item["kind"] == "MemoryAccess")
                        item = kind["enumerants"][1]
                        if bad_location:
                            item["enumerant"] = "Volatile\u202e"
                        where = kind["kind"] + "." + item["enumerant"] + ".capabilities"
                    item["capabilities"] = ["Shader", name]
                    with self.subTest(target=target, bad_location=bad_location, name=repr(name)):
                        with self.assertRaises(SpirvFormatError) as raised:
                            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                        location = where if where.isprintable() else repr(where)
                        rendered = name if name.isprintable() else repr(name)
                        message = str(raised.exception)
                        self.assertEqual(message, f"{location}: unknown capabilities: {rendered}")
                        self.assertTrue(message.isprintable())
                        message.encode("utf-8")
                        item["capabilities"] = ["Shader"]
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
        raw = copy.deepcopy(self.raw)
        raw["instructions"][1]["capabilities"] = ["z", "a", "Shader"]
        with self.assertRaisesRegex(SpirvFormatError, "unknown capabilities: a, z$"):
            normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))

    def test_printing_class_diagnostics_escape_controls(self) -> None:
        values = ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00",
                  "\t", "\x7f", "\u200b", "Ordinary", "日本語")
        for value in values:
            rendered = value if value.isprintable() else repr(value)
            for target in ("duplicate", "unknown-class", "unknown-opname"):
                raw = copy.deepcopy(self.raw)
                if target == "duplicate":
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
                with self.subTest(value=value, target=target):
                    with self.assertRaises(SpirvFormatError) as caught:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(caught.exception)
                    self.assertEqual(message, expected)
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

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

    def test_direct_numeric_fields_reject_subclasses(self) -> None:
        class IntTrap(int):
            def __lt__(self, other):
                raise AssertionError("unexpected comparison")

            def __gt__(self, other):
                raise AssertionError("unexpected comparison")

        class StringSubclass(str):
            pass

        digest = str(self.source["grammar_sha256"])
        for value in (IntTrap(1), IntTrap(-1), IntTrap(2**32)):
            for field in ("opcode", "enumerant"):
                with self.subTest(field=field, value=int(value)):
                    raw = copy.deepcopy(self.raw)
                    if field == "opcode":
                        raw["instructions"][1]["opcode"] = value
                    else:
                        raw["operand_kinds"][4]["enumerants"][1]["value"] = value
                    with self.assertRaisesRegex(SpirvFormatError, "must be an integer"):
                        normalize_grammar(raw, self.source, digest)
        for value in (StringSubclass("1"), StringSubclass("0x1")):
            raw = copy.deepcopy(self.raw)
            raw["operand_kinds"][4]["enumerants"][1]["value"] = value
            with self.assertRaisesRegex(SpirvFormatError, "must be an integer or integer string"):
                normalize_grammar(raw, self.source, digest)
        self.assertEqual(normalize_grammar(self.raw, self.source, digest), self.catalog)

    def test_enumerant_word_range_and_numeric_identity(self) -> None:
        digest = str(self.source["grammar_sha256"])
        for index, value, numeric in (
            (0, 0, 0), (0, "0x0", 0),
            (1, 1, 1), (1, "1", 1), (1, "0x0001", 1),
            (1, 0xFFFFFFFF, 0xFFFFFFFF),
            (1, "4294967295", 0xFFFFFFFF), (1, "0xffffffff", 0xFFFFFFFF),
        ):
            with self.subTest(value=value):
                raw = copy.deepcopy(self.raw)
                item = raw["operand_kinds"][4]["enumerants"][index]
                item["value"] = value
                catalog = normalize_grammar(raw, self.source, digest)
                target = next(kind for kind in catalog["operand_kinds"]
                              if kind["kind"] == "MemoryAccess")
                normalized = next(entry for entry in target["enumerants"]
                                  if entry["enumerant"] == item["enumerant"])
                self.assertEqual(normalized["value"], value)
                self.assertIs(type(normalized["value"]), type(value))
                self.assertEqual(normalized["numeric_value"], numeric)
                self.assertEqual(normalized["id"], f"spirv:enumerant:MemoryAccess:{numeric}")
                if index == 1:
                    alias = catalog["enumerant_name_index"]["MemoryAccess.VolatileKHR"]
                    self.assertEqual(alias["id"], normalized["id"])
                    self.assertEqual(alias["numeric_value"], numeric)
                # Identical numeric values in distinct kinds are not collisions.
                self.assertEqual(catalog["enumerant_name_index"]["Capability.Shader"]["numeric_value"], 1)

        for value in (True, False, None, 1.0, -1, "-1", 0x100000000,
                      "0x100000000", "4294967296", "not-an-int", ""):
            with self.subTest(invalid=value):
                raw = copy.deepcopy(self.raw)
                raw["operand_kinds"][4]["enumerants"][1]["value"] = value
                with self.assertRaisesRegex(
                    SpirvFormatError,
                    r"operand_kinds\[4\]\.enumerants\[1\]\.value",
                ):
                    normalize_grammar(raw, self.source, digest)

        for first in (1, "1", "0x0001"):
            for second in (1, "1", "0x0001"):
                with self.subTest(first=first, second=second):
                    raw = copy.deepcopy(self.raw)
                    entries = raw["operand_kinds"][4]["enumerants"]
                    entries[0]["value"], entries[1]["value"] = first, second
                    with self.assertRaisesRegex(SpirvFormatError, "duplicate numeric value 1"):
                        normalize_grammar(raw, self.source, digest)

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

    def test_duplicate_opcode_diagnostics_escape_controls(self) -> None:
        values = ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00",
                  "\t", "\x7f", "\u200b", "Ordinary", "日本語")
        for value in values:
            for first, second in ((value, "Other"), ("Other", value), (value, value)):
                raw = copy.deepcopy(self.raw)
                raw["instructions"][1]["opname"] = first
                duplicate = copy.deepcopy(raw["instructions"][1])
                duplicate["opname"] = second
                duplicate["aliases"] = []
                raw["instructions"].append(duplicate)
                a = first if first.isprintable() else repr(first)
                b = second if second.isprintable() else repr(second)
                with self.subTest(first=first, second=second):
                    with self.assertRaises(SpirvFormatError) as caught:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(caught.exception)
                    self.assertEqual(message, f"duplicate opcode 5: {a} and {b}")
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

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

    def test_duplicate_operand_kind_diagnostics_escape_controls(self) -> None:
        values = ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00",
                  "\t", "\x7f", "\u200b", "Ordinary", "日本語")
        for value in values:
            rendered = value if value.isprintable() else repr(value)
            for duplicate_kind in (True, False):
                raw = copy.deepcopy(self.raw)
                if duplicate_kind:
                    item = {"category": "Id", "kind": value}
                    raw["operand_kinds"].extend([item, copy.deepcopy(item)])
                    expected = f"duplicate operand kind: {rendered}"
                else:
                    raw["operand_kinds"].append({
                        "category": "ValueEnum", "kind": value,
                        "enumerants": [{"enumerant": "First", "value": 1},
                                       {"enumerant": "Second", "value": 1}],
                    })
                    expected = f"operand kind {rendered} has duplicate numeric value 1; use aliases"
                with self.subTest(value=value, duplicate_kind=duplicate_kind):
                    with self.assertRaises(SpirvFormatError) as caught:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(caught.exception)
                    self.assertEqual(message, expected)
                    self.assertTrue(message.isprintable())
                    message.encode("utf-8")

    def test_unknown_kind_diagnostics_escape_controls(self) -> None:
        values = ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00",
                  "\t", "\x7f", "\u200b", "Ordinary", "日本語")
        for value in values:
            rendered = value if value.isprintable() else repr(value)
            for target in ("operand", "opname", "base", "composite"):
                raw = copy.deepcopy(self.raw)
                instruction = raw["instructions"][1]
                if target == "operand":
                    instruction["operands"][0]["kind"] = value
                    expected = f"{instruction['opname']}.operands[0]: unknown operand kind {rendered}"
                elif target == "opname":
                    instruction["opname"] = value
                    instruction["operands"][0]["kind"] = "Missing"
                    where = f"{value}.operands[0]"
                    location = where if where.isprintable() else repr(where)
                    expected = f"{location}: unknown operand kind Missing"
                else:
                    kind = value if target == "composite" else "ExtraComposite"
                    base = value if target == "base" else "Missing"
                    raw["operand_kinds"].append(
                        {"category": "Composite", "kind": kind, "bases": [base]})
                    expected = (f"operand kind {rendered}.bases[0]: unknown kind Missing"
                                if target == "composite" else
                                f"operand kind ExtraComposite.bases[0]: unknown kind {rendered}")
                with self.subTest(value=value, target=target):
                    with self.assertRaises(SpirvFormatError) as caught:
                        normalize_grammar(raw, self.source, str(self.source["grammar_sha256"]))
                    message = str(caught.exception)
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

    def test_category_and_canonical_alias_diagnostics_escape_controls(self) -> None:
        for value in ("x\nline", "\r", "\x1b", "\u202e", "\u2028", "\x00", "\t", "\x7f", "\u200b", "Ordinary", "日本語"):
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
                    expected = value if value.isprintable() else repr(value)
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
