# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import unittest
import tempfile
from unittest.mock import patch
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, build_queue, read_batch, audit, normalize_selector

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

    def test_direct_artifact_preflight(self):
        for bad in ("", "/root", "../bad", "dir/../bad", "dir/./bad", "dir//bad",
                    "dir/", "a\0b", 1, True, [], {}):
            with self.subTest(artifact=bad), patch("tools.factory_intake.read") as read_mock, patch("tools.factory_intake.sha") as hash_mock, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    audit(Path("."), Path("archive"), REGISTRY, artifact=bad)
                read_mock.assert_not_called()
                hash_mock.assert_not_called()
                run.assert_not_called()
        for name in ("a", "dir/a", "dir with spaces/é"):
            with self.subTest(artifact=name), patch("tools.factory_intake.read", side_effect=RuntimeError("read reached")) as read_mock:
                with self.assertRaisesRegex(RuntimeError, "read reached"):
                    audit(Path("."), Path("archive"), REGISTRY, artifact=name)
                read_mock.assert_called_once()
        with self.assertRaisesRegex(ValueError, "invalid artifact query"):
            normalize_selector("any", "artifact", "a\0b")

    def test_audit_rejects_malformed_coverage_before_git(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40, "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "d" * 64}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        for malformed in (None, [], {}, {"scope": self.coverage["scope"]}):
            with self.subTest(coverage=malformed), patch("tools.factory_intake.read", side_effect=[receipt, malformed]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "coverage document"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_not_called()

    def test_registry_schema_before_archive(self):
        malformed = [None, [], True, 1, {}, *({"schema": value} for value in
                     (None, True, False, 1.0, "1", 0, 2, [], {}))]
        for registry in malformed:
            with self.subTest(registry=registry), patch("tools.factory_intake.read") as read_mock, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "unknown registry schema"):
                    audit(Path("."), Path("archive"), registry)
                read_mock.assert_not_called()
                run.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=RuntimeError("read reached")) as read_mock:
            with self.assertRaisesRegex(RuntimeError, "read reached"):
                audit(Path("."), Path("archive"), {"schema": 1})
            read_mock.assert_called_once_with(Path("archive/manifest.json"))

    def test_manifest_identity_shape_before_hash(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40, "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "d" * 64}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        cases = [(registry, bad, "manifest document type")
                 for bad in (None, [], True, 1, "manifest")]
        for key in ("source_commit", "source_tree", "bundle_sha256", "source_license"):
            cases.append((registry, {k: v for k, v in receipt.items() if k != key}, "archive " + key))
            cases.append(({k: v for k, v in registry.items() if k != key}, receipt, "archive " + key))
            for bad in (None, True, 1, 1.0, "", [], {}, "different"):
                cases.append((registry, {**receipt, key: bad}, "archive " + key))
                if bad != "different":
                    cases.append(({**registry, key: bad}, {**receipt, key: bad}, "archive " + key))
        for bad in (None, True, 1, [], {}, "wrong"):
            cases.append((registry, {**receipt, "kind": bad}, "archive boundary"))
        cases.append((registry, {k: v for k, v in receipt.items() if k != "kind"}, "archive boundary"))
        for reg, rec, reason in cases:
            with self.subTest(registry=reg, receipt=rec), patch("tools.factory_intake.read", return_value=rec), patch("tools.factory_intake.sha") as hash_mock, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, reason):
                    audit(Path("."), Path("archive"), reg)
                hash_mock.assert_not_called()
                run.assert_not_called()
        with patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.sha", side_effect=RuntimeError("hash reached")) as hash_mock:
            with self.assertRaisesRegex(RuntimeError, "hash reached"):
                audit(Path("."), Path("archive"), registry)
            hash_mock.assert_called_once_with(Path("archive/factory-r112.bundle"))

    def test_registry_pinned_digest_shape_before_hash(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40, "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "coverage_sha256": "d" * 64,
                    "source_license": "GPL-3.0-or-later"}
        cases = []
        for key, length in (("source_commit", 40), ("source_tree", 40),
                            ("bundle_sha256", 64), ("coverage_sha256", 64)):
            for bad in ("a" * (length - 1), "a" * (length + 1), "A" * length,
                        "g" * length, " " + "a" * (length - 1),
                        "a" * (length - 1) + "\n", "--all", "HEAD",
                        "a" * (length - 1) + "é", "a" * (length - 1) + "\0"):
                cases.append(({**registry, key: bad}, key))
        for bad in (None, True, 1, [], {}, ""):
            cases.append(({**registry, "coverage_sha256": bad}, "coverage_sha256"))
        cases.append(({k: v for k, v in registry.items() if k != "coverage_sha256"}, "coverage_sha256"))
        for reg, key in cases:
            receipt = {**reg, "kind": "immutable_factory_archive_not_runtime"}
            with self.subTest(key=key, registry=reg), patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.sha") as hash_mock, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "registry digest " + key):
                    audit(Path("."), Path("archive"), reg)
                hash_mock.assert_not_called()
                run.assert_not_called()
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        with patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.sha", side_effect=[registry["bundle_sha256"], RuntimeError("coverage hash reached")]) as hash_mock:
            with self.assertRaisesRegex(RuntimeError, "coverage hash reached"):
                audit(Path("."), Path("archive"), registry)
            self.assertEqual(hash_mock.call_count, 2)

    def test_archive_commit_identity_before_hash(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40,
                    "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "coverage_sha256": "d" * 64,
                    "source_license": "GPL-3.0-or-later"}
        receipt = {k: v for k, v in registry.items() if k != "archive_commit"}
        receipt["kind"] = "immutable_factory_archive_not_runtime"
        values = (None, True, 1, [], {}, "", "a" * 39, "a" * 41,
                  "A" * 40, "g" * 40, "HEAD", "--all",
                  "a" * 39 + "\n", "a" * 39 + "\0")
        cases = [dict(registry, archive_commit=value) for value in values]
        cases.append({k: v for k, v in registry.items() if k != "archive_commit"})
        for bad in cases:
            with self.subTest(registry=bad), patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.sha") as hash_mock, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "registry digest archive_commit"):
                    audit(Path("."), Path("archive"), bad)
                hash_mock.assert_not_called()
                run.assert_not_called()
        with patch("tools.factory_intake.read", return_value=receipt), patch("tools.factory_intake.sha", side_effect=RuntimeError("hash reached")) as hash_mock:
            with self.assertRaisesRegex(RuntimeError, "hash reached"):
                audit(Path("."), Path("archive"), registry)
            hash_mock.assert_called_once_with(Path("archive/factory-r112.bundle"))

    def test_manifest_count_types_before_git(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40, "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "d" * 64}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        receipt["source_history_commits"] = 1
        valid = {"qualified": 2, "catalog": 3, "remaining": 1}
        invalid = [None, [], True, "123", {}]
        for key, count in valid.items():
            invalid.extend({**valid, key: bad} for bad in
                           (None, True, False, float(count), str(count), count + 1, [], {}))
            invalid.append({k: v for k, v in valid.items() if k != key})
        for counts in invalid:
            with self.subTest(counts=counts), patch("tools.factory_intake.read", side_effect=[{**receipt, "coverage": counts}, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "manifest coverage counts"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=[receipt, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run") as run:
            with self.assertRaisesRegex(ValueError, "manifest coverage counts"):
                audit(Path("."), Path("archive"), registry)
            run.assert_not_called()
        # Valid integer counts reach Git; the sentinel avoids executing any archive.
        with patch("tools.factory_intake.read", side_effect=[{**receipt, "coverage": valid}, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
            with self.assertRaisesRegex(RuntimeError, "git reached"):
                audit(Path("."), Path("archive"), registry)
            run.assert_called_once()

    def test_manifest_history_count_before_git(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40, "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "d" * 64}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime",
                   "coverage": {"qualified": 2, "catalog": 3, "remaining": 1}}
        malformed = [receipt] + [{**receipt, "source_history_commits": value}
                                 for value in (None, True, False, 1.0, 0, -1, "1", [], {})]
        for bad in malformed:
            with self.subTest(manifest=bad), patch("tools.factory_intake.read", side_effect=[bad, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "manifest source history count"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_not_called()
        for count in (1, 123):
            with self.subTest(count=count), patch("tools.factory_intake.read", side_effect=[{**receipt, "source_history_commits": count}, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
                with self.assertRaisesRegex(RuntimeError, "git reached"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_called_once()

    def test_combined_queue_size_before_git(self):
        registry = {"schema": 1, "families": [], "archive_commit": "e" * 40, "source_commit": "c" * 40, "source_tree": "a" * 40,
                    "bundle_sha256": "b" * 64, "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "d" * 64}
        request = {"isa": "rv64", "kind": "helper", "value": "a"}
        cases = [(9999, 2, True, False), (10000, 1, True, False),
                 (0, 10001, True, False), (9999, 1, True, True),
                 (10000, 10, False, True), (0, 10000, True, True),
                 (0, 0, True, True)]
        for manual, generated, all_helpers, valid in cases:
            coverage = {**self.coverage, "qualified": {}, "qualified_names": 0,
                        "remaining": [f"h_{i}" for i in range(generated)],
                        "remaining_count": generated, "catalog_helpers": generated,
                        "evidence": []}
            receipt = {**registry, "kind": "immutable_factory_archive_not_runtime",
                       "source_history_commits": 1,
                       "coverage": {"qualified": 0, "catalog": generated, "remaining": generated}}
            with self.subTest(manual=manual, generated=generated, all_helpers=all_helpers), patch("tools.factory_intake.read", side_effect=[receipt, coverage]), patch("tools.factory_intake.sha", side_effect=["b" * 64, "d" * 64]), patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
                if valid:
                    with self.assertRaisesRegex(RuntimeError, "git reached"):
                        audit(Path("."), Path("archive"), registry, batch=[request] * manual, all_helpers=all_helpers)
                    run.assert_called_once()
                else:
                    with self.assertRaisesRegex(ValueError, "batch size"):
                        audit(Path("."), Path("archive"), registry, batch=[request] * manual, all_helpers=all_helpers)
                    run.assert_not_called()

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

    def test_artifact_aliases_keep_distinct_source_paths(self):
        paths = ["source/shift.h", "other/shift.h", "other/shift.c"]
        requests = [{"isa": "any", "kind": "artifact", "value": name}
                    for name in ("shift.h", "source/shift.h", "other/shift.h", "shift.h", "missing/shift.h")]
        def plan(reqs, inventory):
            return build_queue(reqs, {}, inventory, REGISTRY, {}, "runtime-a")
        queue = plan(requests, paths)
        self.assertEqual(queue, plan(list(reversed(requests)), list(reversed(paths))))
        self.assertEqual(queue["requests"], 5)
        self.assertEqual(queue["task_count"], 3)
        tasks = {t["target"]: t for t in queue["tasks"]}
        self.assertEqual(set(tasks), {"source/shift.h", "other/shift.h", "missing/shift.h"})
        for path in paths[:2]:
            with self.subTest(path=path):
                task = tasks[path]
                self.assertEqual(task["selectors"], sorted([path, "shift.h"]))
                self.assertEqual(task["status"], "source_candidate_only")
                self.assertEqual(task["required_gates"], ["identify_contract", "license_review"])
                self.assertIsNone(task["evidence"])
        self.assertEqual(tasks["missing/shift.h"]["status"], "unknown")
        self.assertEqual(tasks["missing/shift.h"]["required_gates"], ["discover_contract"])
        self.assertEqual(len({t["id"] for t in tasks.values()}), 3)
        self.assertEqual(queue["runtime_admitted"], 0)
        self.assertTrue(all(not t["runtime_admitted"] for t in tasks.values()))

    def test_task_identity_binds_every_source_and_backend_revision(self):
        requests = [{"isa": "rv64", "kind": "helper", "value": "fadd_d"},
                    {"isa": "any", "kind": "artifact", "value": "shift.h"}]
        index = {"fadd_d": {"status": "factory_qualified", "revision": "R112"}}
        hashes = {"source/usir.c": "abc", "source/aarch64_emit.c": "def"}
        def plan(registry=REGISTRY, backend=hashes, commit="runtime-a"):
            return build_queue(requests, index, ["source/shift.h"], registry, backend, commit)
        baseline = plan()
        ids = {t["id"] for t in baseline["tasks"]}
        self.assertEqual(len(ids), 2)
        self.assertEqual(baseline, plan(backend=dict(reversed(list(hashes.items())))))
        for field in ("source_commit", "archive_commit"):
            with self.subTest(field=field):
                changed = plan(registry={**REGISTRY, field: "different"})
                self.assertTrue(ids.isdisjoint(t["id"] for t in changed["tasks"]))
        for path in hashes:
            with self.subTest(path=path):
                changed = plan(backend={**hashes, path: "different"})
                self.assertTrue(ids.isdisjoint(t["id"] for t in changed["tasks"]))
        self.assertTrue(ids.isdisjoint(t["id"] for t in plan(commit="runtime-b")["tasks"]))


class BatchParsing(unittest.TestCase):
    def test_valid_arrays(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for requests in ([], [{"isa": "rv64", "kind": "helper", "value": "fadd_d"}]):
                with self.subTest(requests=requests):
                    path.write_text(json.dumps(requests), encoding="utf-8")
                    self.assertEqual(read_batch(path), requests)

    def test_invalid_array_or_duplicate_fields(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for raw in ('null', '{}', 'true', '42', '"batch"',
                        '[{"isa":"rv64","isa":"amd64","kind":"opcode","value":"90"}]',
                        '[{"isa":"rv64","kind":"helper","kind":"helper","value":"fadd_d"}]',
                        '[{"isa":"rv64","kind":"helper","value":"a","value":"b"}]',
                        r'[{"isa":"rv64","\u0069sa":"amd64","kind":"opcode","value":"90"}]',
                        r'[{"isa":"rv64","kind":"helper","value":"a","valu\u0065":"b"}]'):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaises(ValueError):
                        read_batch(path)

    def test_shape_and_size_before_archive_audit(self):
        good = {"isa": "rv64", "kind": "helper", "value": "fadd_d"}
        cases = [([], True), ([good], True), ([good]*10000, True), ([good]*10001, False),
                 ([None], False), ([[]], False), ([{}], False), ([{**good, "extra": 1}], False)]
        for key in good:
            cases.append(([dict((k,v) for k,v in good.items() if k != key)], False))
            for val in (None, True, 1, [], {}, "", "x"*4097):
                cases.append(([{**good,key:val}], False))
            cases.append(([{**good,key:"x"*4096}], True))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/"batch.json"
            for requests, valid in cases:
                with self.subTest(valid=valid, length=len(requests)):
                    path.write_text(json.dumps(requests), encoding="utf-8")
                    if valid:
                        self.assertEqual(read_batch(path), requests)
                    else:
                        with self.assertRaises(ValueError):
                            read_batch(path)


class BatchSelectorPreflight(unittest.TestCase):
    def test_bad_batch_stops_before_archive(self):
        good = {"isa": "rv64", "kind": "helper", "value": "fadd_d"}
        cases = [{}, [None], [{**good,"extra":1}], [good]*10001]
        cases += [[{"isa":isa,"kind":kind,"value":value}] for isa,kind,value in (
            ("amd64","helper","fadd_d"), ("rv64","opcode","90"), ("any","helper","fadd_d"),
            ("amd64","opcode","zz"), ("amd64","opcode","0"), ("amd64","opcode","  "),
            ("amd64","opcode","90"*16), ("any","artifact","/source/a"),
            ("any","artifact","source//a"), ("any","artifact","../a"),
            ("any","artifact","source/./a"), ("any","artifact","source/a/"))]
        for batch in cases:
            with self.subTest(batch=str(batch)[:100]):
                with patch("tools.factory_intake.read", side_effect=AssertionError("archive accessed")) as reader:
                    with self.assertRaises(ValueError):
                        audit(Path("."), Path("unused"), {"schema":1}, batch=batch)
                    reader.assert_not_called()

    def test_valid_batch_reaches_archive(self):
        for batch in (None, [], [{"isa":"rv64","kind":"helper","value":"UNKNOWN"}],
                      [{"isa":"amd64","kind":"opcode","value":"66 C1 EB 04"}],
                      [{"isa":"any","kind":"artifact","value":"missing/file.h"}]):
            with self.subTest(batch=batch):
                with patch("tools.factory_intake.read", side_effect=RuntimeError("archive boundary")) as reader:
                    with self.assertRaisesRegex(RuntimeError,"archive boundary"):
                        audit(Path("."), Path("unused"), {"schema":1}, batch=batch)
                    reader.assert_called_once_with(Path("unused/manifest.json"))

    def test_selector_normalization(self):
        self.assertEqual(normalize_selector("amd64","opcode","66 C1 EB 04"),"66c1eb04")
        self.assertEqual(normalize_selector("amd64","opcode","90"*15),"90"*15)
        self.assertEqual(normalize_selector("rv64","helper","UNKNOWN"),"UNKNOWN")
        self.assertEqual(normalize_selector("any","artifact","missing/file.h"),"missing/file.h")


class BatchByteLimit(unittest.TestCase):
    def test_actual_limit(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            limit = 16 * 1024 * 1024
            for length in (limit - 1, limit, limit + 1):
                with self.subTest(length=length):
                    path.write_bytes(b"[]" + b" " * (length - 2))
                    if length <= limit:
                        self.assertEqual(read_batch(path), [])
                    else:
                        with patch("tools.factory_intake.json.loads", side_effect=AssertionError("parsed oversized batch")) as parser:
                            with self.assertRaisesRegex(ValueError, "batch file exceeds byte limit"):
                                read_batch(path)
                            parser.assert_not_called()

    def test_byte_count_not_character_count(self):
        requests = [{"isa":"any", "kind":"artifact", "value":"é"}]
        raw = json.dumps(requests, ensure_ascii=False).encode("utf-8")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            path.write_bytes(raw)
            with patch("tools.factory_intake.MAX_BATCH_BYTES", len(raw)):
                self.assertEqual(read_batch(path), requests)
            with patch("tools.factory_intake.MAX_BATCH_BYTES", len(raw)-1):
                with self.assertRaisesRegex(ValueError, "batch file exceeds byte limit"):
                    read_batch(path)

    def test_read_is_bounded(self):
        from unittest.mock import MagicMock
        path = MagicMock()
        stream = path.open.return_value.__enter__.return_value
        stream.read.return_value = b" " * 129
        with patch("tools.factory_intake.MAX_BATCH_BYTES", 128):
            with self.assertRaisesRegex(ValueError, "batch file exceeds byte limit"):
                read_batch(path)
        path.open.assert_called_once_with("rb")
        stream.read.assert_called_once_with(129)

    def test_existing_refusals_and_retry(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for raw in (b'null', b'[{"isa":"rv64","isa":"amd64"}]', b'\xff', b'[{"isa":"rv64","kind":"helper","value":42}]'):
                with self.subTest(raw=raw):
                    path.write_bytes(raw)
                    with self.assertRaises(ValueError):
                        read_batch(path)
            path.write_bytes(b'[{"isa":"rv64","kind":"helper","value":"fadd_d"}]')
            self.assertEqual(read_batch(path)[0]["value"], "fadd_d")


class BatchNesting(unittest.TestCase):
    def test_deep_invalid_batches_and_retry(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for raw in (b"[" * 20000 + b"0" + b"]" * 20000,
                        b'{"a":' * 20000 + b"0" + b"}" * 20000):
                with self.subTest(prefix=raw[:8]):
                    path.write_bytes(raw)
                    with self.assertRaisesRegex(ValueError, "batch JSON nesting"):
                        read_batch(path)
            valid = [{"isa": "any", "kind": "artifact", "value": '[{\\"}]'}]
            path.write_text(json.dumps(valid), encoding="utf-8")
            self.assertEqual(read_batch(path), valid)

    def test_decoder_recursion_failure_is_normalized(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            path.write_bytes(b"[]")
            with patch("tools.factory_intake.json.loads", side_effect=RecursionError("decoder depth")):
                with self.assertRaisesRegex(ValueError, "batch JSON nesting") as failure:
                    read_batch(path)
            self.assertIsInstance(failure.exception.__cause__, RecursionError)
            self.assertEqual(read_batch(path), [])

    def test_existing_errors_and_limit_preserved(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for raw in (b'null', b'[{"isa":"rv64","isa":"amd64"}]', b'\xff', b'[[[]]]'):
                with self.subTest(raw=raw):
                    path.write_bytes(raw)
                    with self.assertRaises(ValueError):
                        read_batch(path)
            path.write_bytes(b"[]" + b" " * 15)
            with patch("tools.factory_intake.MAX_BATCH_BYTES", 16):
                with self.assertRaisesRegex(ValueError, "batch file exceeds byte limit"):
                    read_batch(path)
            with patch("tools.factory_intake.MAX_BATCH_BYTES", 17):
                self.assertEqual(read_batch(path), [])


class BatchNumericTokens(unittest.TestCase):
    def test_numeric_tokens_refused_before_conversion(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            tokens = (b"0", b"-1", b"1.5", b"1e999999", b"NaN", b"Infinity", b"-Infinity", b"9" * 100000)
            for token in tokens:
                for field in (b"isa", b"kind", b"value"):
                    fields = {b"isa": b'"rv64"', b"kind": b'"helper"', b"value": b'"fadd_d"'}
                    fields[field] = token
                    raw = b"[{" + b",".join(b'"' + k + b'":' + v for k, v in fields.items()) + b"}]"
                    with self.subTest(token=token[:16], field=field):
                        path.write_bytes(raw)
                        with self.assertRaisesRegex(ValueError, "batch JSON numbers are not permitted"):
                            read_batch(path)
            valid = [{"isa": "any", "kind": "artifact", "value": "NaN/Infinity/123/1e999999"}]
            path.write_text(json.dumps(valid), encoding="utf-8")
            self.assertEqual(read_batch(path), valid)
            path.write_bytes(b"[]")
            self.assertEqual(read_batch(path), [])


class DirectOpcodePreflight(unittest.TestCase):
    def test_invalid_direct_opcode_never_reads(self):
        from tools.factory_intake import main
        for raw in ("", " ", "zz", "0", "90"*16, " "*4097, "90\nzz", "０１", "0x90"):
            with self.subTest(raw=raw[:30]), patch("sys.argv", ["factory_intake", "--archive", "unused", "--opcode", raw]), patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.audit") as auditor, patch("tools.factory_intake.lookup") as matcher, patch("sys.stderr"):
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()
                auditor.assert_not_called()
                matcher.assert_not_called()

    def test_valid_direct_opcode_is_canonicalized(self):
        from tools.factory_intake import main
        for raw, expected in (("66 C1 EB 04", "66c1eb04"), ("90", "90"), ("90"*15, "90"*15), (" "*4094+"90", "90")):
            with self.subTest(raw=raw[:30]), patch("sys.argv", ["factory_intake", "--archive", "unused", "--opcode", raw]), patch("tools.factory_intake.read", return_value={}) as reader, patch("tools.factory_intake.audit", return_value={}) as auditor, patch("tools.factory_intake.lookup", return_value=[]) as matcher, patch("builtins.print") as output:
                main()
                reader.assert_called_once()
                auditor.assert_called_once()
                matcher.assert_called_once_with(expected, {})
                self.assertEqual(json.loads(output.call_args.args[0]), {"matches": []})

    def test_omitted_opcode_keeps_audit_only(self):
        from tools.factory_intake import main
        with patch("sys.argv", ["factory_intake", "--archive", "unused"]), patch("tools.factory_intake.read", return_value={}), patch("tools.factory_intake.audit", return_value={}) as auditor, patch("tools.factory_intake.lookup") as matcher, patch("builtins.print"):
            main()
            auditor.assert_called_once()
            matcher.assert_not_called()


class DirectArtifactBatchPreflight(unittest.TestCase):
    def test_bad_artifact(self):
        from tools.factory_intake import main
        for raw in ("", "/a", "a//b", "a/../b", "a/./b", "a/", "a\0b"):
            with self.subTest(raw=raw), patch("sys.argv", ["factory_intake", "--archive", "unused", "--artifact", raw, "--batch", "unused"]), patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.read_batch") as batch, patch("tools.factory_intake.audit") as auditor, patch("sys.stderr"):
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()
                batch.assert_not_called()
                auditor.assert_not_called()

    def test_bad_batch(self):
        from tools.factory_intake import main
        for request in ({"isa": "rv64", "kind": "opcode", "value": "90"}, {"isa": "amd64", "kind": "opcode", "value": "zz"}, {"isa": "any", "kind": "artifact", "value": "../bad"}):
            with self.subTest(request=request), patch("sys.argv", ["factory_intake", "--archive", "unused", "--batch", "unused"]), patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.read_batch", return_value=[request]) as batch, patch("tools.factory_intake.audit") as auditor, patch("sys.stderr"):
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()
                batch.assert_called_once_with(Path("unused"))
                auditor.assert_not_called()

    def test_valid(self):
        from tools.factory_intake import main
        requests = [{"isa": "amd64", "kind": "opcode", "value": "66 C1 EB 04"}]
        with patch("sys.argv", ["factory_intake", "--archive", "unused", "--artifact", "folder/имя с пробелом", "--batch", "unused"]), patch("tools.factory_intake.read", return_value={}), patch("tools.factory_intake.read_batch", return_value=requests) as batch, patch("tools.factory_intake.audit", return_value={}) as auditor, patch("builtins.print"):
            main()
            batch.assert_called_once_with(Path("unused"))
            auditor.assert_called_once_with(Path("."), Path("unused"), {}, None, "folder/имя с пробелом", requests, False)


class DirectHelperPreflight(unittest.TestCase):
    def test_invalid_helper(self):
        from tools.factory_intake import audit, lookup_helper, normalize_selector
        for bad in ("", "x" * 4097, "a\0b", True, 1, [], {}):
            with self.subTest(bad=repr(bad)[:30]), patch("tools.factory_intake.read") as reader:
                for invoke in (
                    lambda: audit(Path("."), Path("archive"), {}, helper=bad),
                    lambda: normalize_selector("rv64", "helper", bad),
                    lambda: lookup_helper(bad, {}),
                ):
                    with self.assertRaisesRegex(ValueError, "invalid helper query"):
                        invoke()
                reader.assert_not_called()

    def test_cli_invalid_helper(self):
        from tools.factory_intake import main
        for bad in ("", "x" * 4097, "a\0b"):
            with patch("sys.argv", ["factory", "--archive", "unused", "--helper", bad, "--batch", "unused"]), patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.read_batch") as batch, patch("sys.stderr"):
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()
                batch.assert_not_called()

    def test_valid_helper(self):
        from tools.factory_intake import audit, lookup_helper, normalize_selector
        for good in ("foo", "unknown name", "é", "x" * 4096):
            self.assertEqual(normalize_selector("rv64", "helper", good), good)
            self.assertEqual(lookup_helper(good, {})["helper"], good)
            with patch("tools.factory_intake.read", side_effect=RuntimeError("read reached")) as reader:
                with self.assertRaisesRegex(RuntimeError, "read reached"):
                    audit(Path("."), Path("archive"), {"schema": 1}, helper=good)
                reader.assert_called_once_with(Path("archive/manifest.json"))


class SelectorBounds(unittest.TestCase):
    def test_artifact_limits(self):
        from tools.factory_intake import normalize_selector, lookup_artifact
        for bad in ("x" * 4097, "é" * 4097):
            for invoke in (lambda: normalize_selector("any", "artifact", bad),
                           lambda: lookup_artifact(bad, [])):
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    invoke()
        for good in ("x" * 4096, "é" * 4096, "folder/имя с пробелом"):
            self.assertEqual(normalize_selector("any", "artifact", good), good)
            self.assertEqual(lookup_artifact(good, [good])[0]["path"], good)

    def test_opcode_normalization_limits(self):
        from tools.factory_intake import normalize_selector
        for bad in (None, True, 1, [], {}, b"90", "", " " * 4095 + "90"):
            with self.subTest(bad=repr(bad)[:40]):
                with self.assertRaisesRegex(ValueError, "opcode query length or type"):
                    normalize_selector("amd64", "opcode", bad)
        for good, canonical in ((" " * 4094 + "90", "90"), ("66 C1 EB 04", "66c1eb04"), ("90" * 15, "90" * 15)):
            self.assertEqual(normalize_selector("amd64", "opcode", good), canonical)

    def test_oversized_artifact_before_io(self):
        from tools.factory_intake import audit, main
        for bad in ("x" * 4097, "é" * 4097):
            with patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.read_batch") as batch:
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    audit(Path("."), Path("unused"), {}, artifact=bad)
                with patch("sys.argv", ["factory", "--archive", "unused", "--artifact", bad, "--batch", "unused"]), patch("sys.stderr"):
                    with self.assertRaises(SystemExit) as exc:
                        main()
                    self.assertEqual(exc.exception.code, 2)
                reader.assert_not_called()
                batch.assert_not_called()


class EvidenceJson(unittest.TestCase):
    def test_strict_evidence(self):
        from tools.factory_intake import read
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            for raw, message in ((r'{"schema":0,"schema":1}', "duplicate evidence field"),
                                 (r'{"nested":{"x":1,"\u0078":2}}', "duplicate evidence field"),
                                 (r'{"nested":[{"x":1,"x":2}]}', "duplicate evidence field"),
                                 ('{"x":NaN}', "nonfinite evidence JSON constant"),
                                 ('{"x":Infinity}', "nonfinite evidence JSON constant"),
                                 ('{"x":-Infinity}', "nonfinite evidence JSON constant")):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, message):
                        read(path)
            path.write_text('{"schema":1,"nested":[{"x":1},{"x":2}],"name":"é","ratio":0.5}', encoding="utf-8")
            self.assertEqual(read(path), {"schema":1,"nested":[{"x":1},{"x":2}],"name":"é","ratio":0.5})

    def test_finite_exponents(self):
        from tools.factory_intake import read
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            for raw in ('{"x":1e999}', '{"x":-1E999}', '{"nested":[{"x":1.8e308}]}', '[-1.8e308]'):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaisesRegex(ValueError, "nonfinite evidence JSON number"):
                        read(path)
            for raw, expected in (('{"x":1e308}', {"x":1e308}),
                                  ('[-1e308,0.5,1e-999,7]', [-1e308,0.5,0.0,7])):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    self.assertEqual(read(path), expected)

    def test_evidence_nesting_failure(self):
        from tools.factory_intake import read
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            depth = 10000
            for raw in ('[' * depth + '0' + ']' * depth,
                        '{"a":' * depth + '0' + '}' * depth,
                        '{"a":' + '[' * depth + '0' + ']' * depth + '}'):
                path.write_text(raw, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "evidence JSON nesting exceeds decoder limit") as exc:
                    read(path)
                self.assertIsInstance(exc.exception.__cause__, RecursionError)
            path.write_text('{"a":[[1],{"b":2}]}', encoding="utf-8")
            self.assertEqual(read(path), {"a":[[1],{"b":2}]})


class ShiftProofShape(unittest.TestCase):
    def test_receipt_shape(self):
        from tools.factory_intake import validate_shift_proof
        rule = {"templates": 1344, "logical_sha256": "a" * 64}
        meta = {"counts": {"model_proven": 1344}, "logical_sha256": "a" * 64,
                "usir_semantics_sha256": "b" * 64, "native_emitter_sha256": "c" * 64}
        proof = {"metadata": meta, "blocked": []}
        self.assertEqual(validate_shift_proof(proof, rule), meta)
        bad = [None, [], {}, {"metadata": []}, {"metadata": meta}]
        bad += [{**proof, "blocked": v} for v in (None, False, 0, "", {}, ["blocked"])]
        bad += [{**proof, "metadata": {**meta, "counts": v}} for v in
                (None, [], {}, {"model_proven": 1344.0}, {"model_proven": True},
                 {"model_proven": 1343}, {"model_proven": 1344, "other": 0})]
        for key in ("logical_sha256", "usir_semantics_sha256", "native_emitter_sha256"):
            bad += [{**proof, "metadata": {**meta, key: v}} for v in
                    (None, 1, "A" * 64, "a" * 63, "g" * 64)]
        bad += [{**proof, "metadata": {**meta, "logical_sha256": "d" * 64}}]
        for value in bad:
            with self.subTest(value=value), self.assertRaises(ValueError):
                validate_shift_proof(value, rule)
        for v in (None, True, 1344.0, 0, -1, "1344"):
            with self.subTest(templates=v), self.assertRaises(ValueError):
                validate_shift_proof(proof, {**rule, "templates": v})


class ShiftReceiptFilename(unittest.TestCase):
    def test_filename(self):
        from pathlib import Path
        from unittest.mock import patch
        from tools.factory_intake import read_shift_proof
        for v in (None, False, [], {}, "", ".json", "../proof.json", "/proof.json",
                  "a/b.json", "a\\b.json", "C:proof.json", "a\0.json", "a.json\n",
                  "é.json", "a"*251+".json", "proof.txt"):
            with self.subTest(v=v), patch("tools.factory_intake.read") as r:
                with self.assertRaisesRegex(ValueError, "shift receipt filename"):
                    read_shift_proof(Path("archive"), {"receipt": v})
                r.assert_not_called()
        with patch("tools.factory_intake.read", return_value={"ok": True}) as r:
            self.assertEqual(read_shift_proof(Path("archive"), {"receipt": "r61-shift-summary.json"}), {"ok": True})
            r.assert_called_once_with(Path("archive/r61-shift-summary.json"))


class FamilyRegistryShape(unittest.TestCase):
    def test_family_shapes_before_git(self):
        from tools.factory_intake import validate_families
        family = REGISTRY["families"][0]
        cases = [None, {}, "families", [None], [family, dict(family)]]
        for key, values in {
            "id": [None, "", "bad\0id", []],
            "opcode": [None, "c0", [], ["C0"], ["xyz"], ["c0", "c0"], [[]]],
            "groups": [None, "4", [], [True], [4.0], [-1], [8], [4, 4], [[]]],
            "candidate_prs": [None, "147", [False], [147.0], [0], [147, 147], [[]]],
            "admission": [None, "", True],
        }.items():
            cases.extend([[{**family, key: value}] for value in values])
            cases.append([{k: v for k, v in family.items() if k != key}])
        invalid = [{**REGISTRY, "families": families} for families in cases]
        invalid.append({k: v for k, v in REGISTRY.items() if k != "families"})
        receipt = {**REGISTRY, "kind": "immutable_factory_archive_not_runtime",
                   "source_history_commits": 1,
                   "coverage": {"qualified": 0, "catalog": 0, "remaining": 0}}
        cov = {"schema": 1, "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
               "qualified_names": 0, "remaining_count": 0, "catalog_helpers": 0,
               "qualified": {}, "remaining": [], "evidence": []}
        def probe(registry, valid):
            with patch("tools.factory_intake.read", side_effect=[receipt, cov]), \
                 patch("tools.factory_intake.sha", side_effect=[REGISTRY["bundle_sha256"], REGISTRY["coverage_sha256"]]), \
                 patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
                if valid:
                    with self.assertRaisesRegex(RuntimeError, "git reached"):
                        audit(Path("."), Path("archive"), registry)
                    run.assert_called_once()
                else:
                    with self.assertRaisesRegex(ValueError, "registry famil"):
                        audit(Path("."), Path("archive"), registry)
                    run.assert_not_called()
        for registry in invalid:
            with self.subTest(registry=registry):
                probe(registry, False)
        validate_families(REGISTRY)
        probe(REGISTRY, True)
        probe({**REGISTRY, "families": []}, True)
