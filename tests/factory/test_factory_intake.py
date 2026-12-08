# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import io
import json
import unittest
import tempfile
from pathlib import Path
from unittest.mock import patch
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, build_queue, read_batch, main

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

    def test_cli_rejects_invalid_batch_before_audit(self):
        good = {"isa": "rv64", "kind": "helper", "value": "fadd_d"}
        invalid = ['null', '[{}]', '[null]',
                   '[{"isa":"rv64","isa":"amd64","kind":"helper","value":"fadd_d"}]',
                   json.dumps([{**good, "extra": True}]),
                   json.dumps([{**good, "value": "x"*4097}]),
                   json.dumps([good]*10001)]
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "unused-archive"
            path = root / "batch.json"
            argv = ["factory_intake", "--root", str(root), "--archive", str(archive),
                    "--batch", str(path)]
            with patch("sys.argv", argv), patch("tools.factory_intake.read", return_value={}) as registry, \
                 patch("tools.factory_intake.audit", return_value={"admitted": 0}) as audit, \
                 patch("sys.stdout", new_callable=io.StringIO) as out:
                for raw in invalid:
                    with self.subTest(raw_length=len(raw)):
                        path.write_text(raw, encoding="utf-8")
                        with self.assertRaises(ValueError):
                            main()
                        audit.assert_not_called()
                        self.assertEqual(out.getvalue(), "")
                for requests in ([], [good], [good]*10000):
                    with self.subTest(valid_length=len(requests)):
                        path.write_text(json.dumps(requests), encoding="utf-8")
                        audit.reset_mock()
                        out.seek(0)
                        out.truncate(0)
                        main()
                        audit.assert_called_once_with(root, archive, registry.return_value,
                                                     None, None, requests, False)
                        self.assertEqual(json.loads(out.getvalue()), {"admitted": 0})
