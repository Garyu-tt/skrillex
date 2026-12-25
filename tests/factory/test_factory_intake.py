# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import tempfile
import unittest
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, read

REGISTRY = json.loads(Path("tools/factory-intake-r112.json").read_text())


class StrictJsonRead(unittest.TestCase):
    def test_rejects_duplicate_keys_at_any_object_depth(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            for payload in ('{"schema": 1, "schema": 2}',
                            '{"evidence": [{"revision": "A", "revision": "B"}]}'):
                path.write_text(payload, encoding="utf-8")
                with self.subTest(payload=payload), self.assertRaisesRegex(ValueError, "duplicate JSON key"):
                    read(path)

    def test_accepts_unique_keys(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            path.write_text('{"schema": 1, "evidence": [{"revision": "A"}]}', encoding="utf-8")
            self.assertEqual(read(path), {"schema": 1, "evidence": [{"revision": "A"}]})

    def test_rejects_non_standard_numeric_constants(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            payloads = (
                "NaN",
                '{"nested": [Infinity]}',
                '{"nested": {"value": -Infinity}}',
            )
            for payload in payloads:
                path.write_text(payload, encoding="utf-8")
                with self.subTest(payload=payload), self.assertRaisesRegex(
                    ValueError, "non-standard JSON constant"
                ):
                    read(path)

    def test_accepts_finite_standard_json_numbers(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            path.write_text('{"integer": 7, "fraction": 1.25, "exponent": 1e308}',
                            encoding="utf-8")
            self.assertEqual(read(path), {"integer": 7, "fraction": 1.25, "exponent": 1e308})

    def test_normalizes_invalid_utf8_to_value_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            path.write_bytes(b'{"schema": 1, "value": "\\xff"}')
            with self.assertRaisesRegex(ValueError, "invalid JSON"):
                read(path)


class IntakeLookup(unittest.TestCase):
    def test_current_blocker(self):
        self.assertEqual(lookup("66 c1 eb 04", REGISTRY), ["amd64.group2.immediate-register"])
    def test_register_shift(self):
        for raw in ("d0 e8","d2 f8","66 d1 e0","66 41 d3 eb"):
            self.assertEqual(lookup(raw, REGISTRY), ["amd64.group2.narrow-register-one-cl"])
    def test_rejected(self):
        for raw in ("","66 c1 eb","66 c1 2b 04","f0 66 c1 eb 04","c1 f0 04","66 c0 e8 04",
                    "d1 e0","66 48 d1 e0","66 c1 eb 04 90","d0 c0"):
            self.assertEqual(lookup(raw, REGISTRY), [])


class HelperIndex(unittest.TestCase):
    def setUp(self):
        self.coverage = {
            "schema": 1,
            "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
            "catalog_helpers": 3, "qualified_names": 2, "remaining_count": 1,
            "qualified": {"fadd_d": "R1", "vadd_vv_b": "R1"},
            "remaining": ["csrr"],
            "evidence": [{"revision": "R1", "helpers": 2, "cases_per_host": 32,
                          "manifest_sha256": "a" * 64, "receipt_sha256": "b" * 64}]
        }

    def test_exact_lookup(self):
        index = helper_index(self.coverage)
        self.assertEqual(len(index), 3)
        found = lookup_helper("fadd_d", index)
        self.assertEqual(found["status"], "factory_qualified")
        self.assertEqual(found["revision"], "R1")
        self.assertEqual(found["evidence"]["receipt_sha256"], "b" * 64)
        self.assertEqual(lookup_helper("csrr", index)["status"], "not_qualified")
        for name in ("FADD_D", "fadd", "SHR"):
            self.assertEqual(lookup_helper(name, index)["status"], "unknown")
        self.assertTrue(all(not x["runtime_admitted"] for x in index.values()))

    def test_invalid_catalog(self):
        for key, value in (
            ("schema", 2), ("scope", "guest_isa"), ("catalog_helpers", 4),
            ("qualified_names", 1), ("remaining_count", 2),
            ("remaining", ["fadd_d"]), ("remaining", ["csrr", "csrr"]),
            ("qualified", {"fadd_d": "R2", "vadd_vv_b": "R1"}),
            ("qualified", {"../bad": "R1", "vadd_vv_b": "R1"}),
        ):
            with self.subTest(key=key, value=value):
                invalid = copy.deepcopy(self.coverage)
                invalid[key] = value
                with self.assertRaises(ValueError):
                    helper_index(invalid)

    def test_rejects_boolean_or_non_integer_counts(self):
        for key, value in (("schema", True), ("catalog_helpers", True),
                           ("qualified_names", False), ("remaining_count", 1.0)):
            with self.subTest(key=key):
                invalid = copy.deepcopy(self.coverage)
                invalid[key] = value
                with self.assertRaises(ValueError):
                    helper_index(invalid)

    def test_rejects_non_object_coverage(self):
        for invalid in (None, [], "coverage"):
            with self.subTest(invalid=invalid):
                with self.assertRaises(ValueError):
                    helper_index(invalid)

    def test_rejects_malformed_evidence_records(self):
        for revision in (True, 7, [], ""):
            invalid = copy.deepcopy(self.coverage)
            invalid["evidence"][0]["revision"] = revision
            with self.subTest(revision=revision):
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        invalid = copy.deepcopy(self.coverage)
        invalid["evidence"] = [None]
        with self.assertRaises(ValueError):
            helper_index(invalid)
        for key in ("manifest_sha256", "receipt_sha256", "revision",
                    "helpers", "cases_per_host"):
            invalid = copy.deepcopy(self.coverage)
            del invalid["evidence"][0][key]
            with self.subTest(missing=key), self.assertRaises(ValueError):
                helper_index(invalid)

    def test_invalid_evidence(self):
        for key, value in (("helpers", 1), ("cases_per_host", 0),
                           ("receipt_sha256", "not-a-digest")):
            invalid = copy.deepcopy(self.coverage)
            invalid["evidence"][0][key] = value
            with self.assertRaises(ValueError):
                helper_index(invalid)
        invalid = copy.deepcopy(self.coverage)
        invalid["evidence"].append(copy.deepcopy(invalid["evidence"][0]))
        with self.assertRaises(ValueError):
            helper_index(invalid)


class ArtifactLookup(unittest.TestCase):
    def test_exact_paths_and_basenames(self):
        paths = ["source/x64_uied_shift.h", "other/x64_uied_shift.h", "source/shift.c"]
        result = lookup_artifact("x64_uied_shift.h", paths)
        self.assertEqual([r["path"] for r in result],
                         ["other/x64_uied_shift.h", "source/x64_uied_shift.h"])
        self.assertTrue(all(not r["runtime_admitted"] for r in result))
        self.assertEqual(len(lookup_artifact("source/x64_uied_shift.h", paths)), 1)
        self.assertEqual(lookup_artifact("shift", paths), [])
        for bad in ("", "../shift.c", "/source/shift.c", "source//shift.c"):
            with self.assertRaises(ValueError):
                lookup_artifact(bad, paths)
