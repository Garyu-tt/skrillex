# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import unittest
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact

REGISTRY = json.loads(Path("tools/factory-intake-r112.json").read_text())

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

    def test_count_types_cannot_alias_integers(self):
        valid = copy.deepcopy(self.coverage)
        valid["qualified"].pop("vadd_vv_b")
        valid["qualified_names"] = 1
        valid["catalog_helpers"] = 2
        valid["evidence"][0]["helpers"] = 1
        self.assertEqual(len(helper_index(valid)), 2)
        for key in ("schema", "qualified_names", "remaining_count", "catalog_helpers"):
            values = [float(valid[key])]
            if valid[key] == 1:
                values.append(True)
            for value in values:
                with self.subTest(key=key, value=value):
                    invalid = copy.deepcopy(valid)
                    invalid[key] = value
                    with self.assertRaises(ValueError):
                        helper_index(invalid)
        for value in (True, 1.0):
            with self.subTest(helpers=value):
                invalid = copy.deepcopy(valid)
                invalid["evidence"][0]["helpers"] = value
                with self.assertRaises(ValueError):
                    helper_index(invalid)

    def test_revision_identity_types(self):
        self.assertEqual(len(helper_index(self.coverage)), 3)
        for revision in (None, True, 1, 1.0, "", [], {}):
            with self.subTest(revision=revision):
                invalid = copy.deepcopy(self.coverage)
                invalid["evidence"][0]["revision"] = revision
                invalid["qualified"] = {name: revision for name in invalid["qualified"]}
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        # Python's numeric equality must not bind a helper to a different revision.
        for evidence, qualified in ((1, True), (True, 1.0)):
            with self.subTest(evidence=evidence, qualified=qualified):
                invalid = copy.deepcopy(self.coverage)
                invalid["evidence"][0]["revision"] = evidence
                invalid["qualified"] = {name: qualified for name in invalid["qualified"]}
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        for revision in (None, True, 1, 1.0, "", [], {}):
            with self.subTest(qualified_only=revision):
                invalid = copy.deepcopy(self.coverage)
                invalid["qualified"]["fadd_d"] = revision
                with self.assertRaises(ValueError):
                    helper_index(invalid)

    def test_evidence_container_and_entry_shape(self):
        for value in (None, True, 1, 1.0, "", {}, "R1"):
            with self.subTest(container=value):
                invalid = copy.deepcopy(self.coverage)
                invalid["evidence"] = value
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        for value in (None, True, 1, 1.0, "", [], "R1"):
            with self.subTest(entry=value):
                invalid = copy.deepcopy(self.coverage)
                invalid["evidence"] = [value]
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        for key in self.coverage["evidence"][0]:
            with self.subTest(missing=key):
                invalid = copy.deepcopy(self.coverage)
                del invalid["evidence"][0][key]
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        invalid = copy.deepcopy(self.coverage)
        del invalid["evidence"]
        with self.assertRaises(ValueError):
            helper_index(invalid)
        self.assertEqual(len(helper_index(self.coverage)), 3)
        empty = copy.deepcopy(self.coverage)
        empty["qualified"] = {}
        empty["qualified_names"] = 0
        empty["catalog_helpers"] = 1
        empty["evidence"] = []
        self.assertEqual(lookup_helper("csrr", helper_index(empty))["status"], "not_qualified")

    def test_coverage_document_shape(self):
        for value in (None, True, 1, 1.0, "", [], ["schema"]):
            with self.subTest(document=value):
                with self.assertRaises(ValueError):
                    helper_index(value)
        for key in self.coverage:
            with self.subTest(missing=key):
                invalid = copy.deepcopy(self.coverage)
                del invalid[key]
                with self.assertRaises(ValueError):
                    helper_index(invalid)
        self.assertEqual(helper_index(self.coverage),
                         helper_index(dict(self.coverage, metadata="optional")))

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
