# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import unittest
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, build_queue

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


class BatchQueue(unittest.TestCase):
    def plan(self, requests, commit="runtime-a"):
        index = {"fadd_d": {"status": "factory_qualified", "revision": "R112"},
                 "csrr": {"status": "not_qualified"}}
        return build_queue(requests, index, ["source/x64_uied_shift.h"],
                           REGISTRY, {"source/usir.c": "abc"}, commit)

    def test_batch_deduplicates_without_cross_isa_aliasing(self):
        requests = [
            {"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"},
            {"isa": "amd64", "kind": "opcode", "value": "66C1EB04"},
            {"isa": "amd64", "kind": "opcode", "value": "66 c1 e3 02"},
            {"isa": "amd64", "kind": "opcode", "value": "90"},
            {"isa": "rv64", "kind": "helper", "value": "fadd_d"},
            {"isa": "rv64", "kind": "helper", "value": "csrr"},
            {"isa": "rv64", "kind": "helper", "value": "SHR"},
            {"isa": "any", "kind": "artifact", "value": "x64_uied_shift.h"},
            {"isa": "any", "kind": "artifact", "value": "source/x64_uied_shift.h"},
        ]
        plan = self.plan(requests)
        self.assertEqual(plan, self.plan(list(reversed(requests))))
        self.assertEqual(plan["task_count"], 6)
        tasks = {t["target"]: t for t in plan["tasks"]}
        self.assertEqual(tasks["amd64.group2.immediate-register"]["selectors"],
                         ["66c1e302", "66c1eb04"])
        self.assertEqual(tasks["90"]["status"], "unmapped")
        self.assertEqual(tasks["csrr"]["required_gates"], ["factory_qualification"])
        self.assertEqual(tasks["SHR"]["status"], "unknown")
        self.assertEqual(tasks["fadd_d"]["evidence"]["revision"], "R112")
        self.assertEqual(plan["runtime_admitted"], 0)
        self.assertTrue(all(not t["runtime_admitted"] for t in plan["tasks"]))
        self.assertTrue(set(t["id"] for t in plan["tasks"]).isdisjoint(
            t["id"] for t in self.plan(requests, "runtime-b")["tasks"]))

    def test_fail_closed_requests(self):
        for request in ({"isa": "amd64", "kind": "helper", "value": "fadd_d"},
                        {"isa": "amd64", "kind": "opcode", "value": "zz"},
                        {"isa": "amd64", "kind": "opcode", "value": "90" * 16},
                        {"isa": "rv64", "kind": "helper", "value": "fadd_d", "admit": True}):
            with self.assertRaises(ValueError):
                self.plan([request])
        with self.assertRaises(ValueError):
            self.plan([{}] * 10001)


class BatchIdentity(unittest.TestCase):
    def test_artifact_fanout_and_identity_binding(self):
        paths = ["a/shared.h", "b/shared.h", "shared.h"]
        selectors = ["shared.h", "a/shared.h", "a/shared.h", "missing.h"]
        requests = [{"isa": "any", "kind": "artifact", "value": s} for s in selectors]
        hashes = {"source/usir.c": "a" * 64, "source/aarch64_emit.c": "b" * 64}

        def plan(registry=REGISTRY, backend=hashes, commit="runtime-a", reqs=requests, inventory=paths):
            return build_queue(reqs, {}, inventory, registry, backend, commit)

        baseline = plan()
        self.assertEqual(baseline, plan(backend=dict(reversed(list(hashes.items()))),
                                        reqs=list(reversed(requests)), inventory=list(reversed(paths))))
        self.assertEqual(baseline["requests"], 4)
        self.assertEqual(baseline["task_count"], 4)
        tasks = {t["target"]: t for t in baseline["tasks"]}
        self.assertEqual(set(tasks), set(paths) | {"missing.h"})
        for path in paths:
            self.assertEqual(tasks[path]["status"], "source_candidate_only")
            self.assertEqual(tasks[path]["selectors"], sorted({"shared.h", path} if path == "a/shared.h" else {"shared.h"}))
        self.assertEqual(tasks["missing.h"]["status"], "unknown")
        self.assertEqual(baseline["runtime_admitted"], 0)
        self.assertTrue(all(not t["runtime_admitted"] for t in tasks.values()))
        ids = {t["id"] for t in tasks.values()}
        for field in ("source_commit", "archive_commit"):
            with self.subTest(field=field):
                changed = plan(registry={**REGISTRY, field: "f" * 40})
                self.assertTrue(ids.isdisjoint(t["id"] for t in changed["tasks"]))
        for path in hashes:
            with self.subTest(path=path):
                changed = plan(backend={**hashes, path: "c" * 64})
                self.assertTrue(ids.isdisjoint(t["id"] for t in changed["tasks"]))
        self.assertTrue(ids.isdisjoint(t["id"] for t in plan(commit="runtime-b")["tasks"]))
