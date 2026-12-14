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

    def test_audit_rejects_malformed_coverage_before_git(self):
        registry = {"schema": 1, "source_commit": "c", "source_tree": "t",
                    "bundle_sha256": "b", "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "v", "families": []}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        for malformed in (None, [], {}, {"scope": self.coverage["scope"]}):
            with self.subTest(coverage=malformed), patch("tools.factory_intake.read", side_effect=[receipt, malformed]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "coverage document"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_not_called()

    def test_manifest_count_types_before_git(self):
        registry = {"schema": 1, "source_commit": "c", "source_tree": "t",
                    "bundle_sha256": "b", "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "v", "families": []}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        receipt["source_history_commits"] = 1
        valid = {"qualified": 2, "catalog": 3, "remaining": 1}
        invalid = [None, [], True, "123", {}]
        for key, count in valid.items():
            invalid.extend({**valid, key: bad} for bad in
                           (None, True, False, float(count), str(count), count + 1, [], {}))
            invalid.append({k: v for k, v in valid.items() if k != key})
        for counts in invalid:
            with self.subTest(counts=counts), patch("tools.factory_intake.read", side_effect=[{**receipt, "coverage": counts}, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "manifest coverage counts"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=[receipt, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run") as run:
            with self.assertRaisesRegex(ValueError, "manifest coverage counts"):
                audit(Path("."), Path("archive"), registry)
            run.assert_not_called()
        # Valid integer counts reach Git; the sentinel avoids executing any archive.
        with patch("tools.factory_intake.read", side_effect=[{**receipt, "coverage": valid}, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
            with self.assertRaisesRegex(RuntimeError, "git reached"):
                audit(Path("."), Path("archive"), registry)
            run.assert_called_once()

    def test_manifest_history_count_before_git(self):
        registry = {"schema": 1, "source_commit": "c", "source_tree": "t",
                    "bundle_sha256": "b", "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "v", "families": []}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime",
                   "coverage": {"qualified": 2, "catalog": 3, "remaining": 1}}
        malformed = [receipt] + [{**receipt, "source_history_commits": value}
                                 for value in (None, True, False, 1.0, 0, -1, "1", [], {})]
        for bad in malformed:
            with self.subTest(manifest=bad), patch("tools.factory_intake.read", side_effect=[bad, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "manifest source history count"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_not_called()
        for count in (1, 123):
            with self.subTest(count=count), patch("tools.factory_intake.read", side_effect=[{**receipt, "source_history_commits": count}, self.coverage]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
                with self.assertRaisesRegex(RuntimeError, "git reached"):
                    audit(Path("."), Path("archive"), registry)
                run.assert_called_once()

    def test_combined_queue_size_before_git(self):
        registry = {"schema": 1, "source_commit": "c", "source_tree": "t",
                    "bundle_sha256": "b", "source_license": "GPL-3.0-or-later",
                    "coverage_sha256": "v", "families": []}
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
            with self.subTest(manual=manual, generated=generated, all_helpers=all_helpers), patch("tools.factory_intake.read", side_effect=[receipt, coverage]), patch("tools.factory_intake.sha", side_effect=["b", "v"]), patch("tools.factory_intake.subprocess.run", side_effect=RuntimeError("git reached")) as run:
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

    def test_duplicate_field_diagnostic_is_printable(self):
        keys = ("isa", "é", "\n", "\r", "\t", "\x00", "\x1b", "\u202e",
                "\ud800", "\udfff", "\u2028", "a'b", 'a"b', "\\",
                "PRIVATE-SYNTHETIC-" + "x" * 10000)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for index, key in enumerate(keys):
                quoted = json.dumps(key)
                duplicate = "{" + quoted + ':"a",' + quoted + ':"b"}'
                for raw in ("[" + duplicate + "]",
                            '[{"isa":"rv64","kind":"helper","value":' + duplicate + "}]"):
                    with self.subTest(key_index=index):
                        path.write_text(raw, encoding="utf-8")
                        with self.assertRaises(ValueError) as raised:
                            read_batch(path)
                        message = str(raised.exception)
                        self.assertEqual(message, "duplicate batch field")
                        self.assertTrue(message.isprintable())
                        message.encode("utf-8")
                requests = [{"isa": "rv64", "kind": "helper", "value": "fadd_d"}]
                path.write_text(json.dumps(requests), encoding="utf-8")
                self.assertEqual(read_batch(path), requests)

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
                        audit(Path("."), Path("unused"), {"schema":1, "families":[]}, batch=batch)
                    reader.assert_not_called()

    def test_valid_batch_reaches_archive(self):
        for batch in (None, [], [{"isa":"rv64","kind":"helper","value":"UNKNOWN"}],
                      [{"isa":"amd64","kind":"opcode","value":"66 C1 EB 04"}],
                      [{"isa":"any","kind":"artifact","value":"missing/file.h"}]):
            with self.subTest(batch=batch):
                with patch("tools.factory_intake.read", side_effect=RuntimeError("archive boundary")) as reader:
                    with self.assertRaisesRegex(RuntimeError,"archive boundary"):
                        audit(Path("."), Path("unused"), {"schema":1, "families":[]}, batch=batch)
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

class ExpandedTaskLimit(unittest.TestCase):
    def test_fanout_boundary(self):
        request = {"isa": "any", "kind": "artifact", "value": "shift.h"}
        paths = [f"dir{i}/shift.h" for i in range(10001)]
        def plan(reqs, inventory):
            return build_queue(reqs, {}, inventory, REGISTRY, {}, "runtime-a")
        for count in (9999, 10000):
            q = plan([request], paths[:count])
            self.assertEqual(q["task_count"], count)
            self.assertEqual(q["runtime_admitted"], 0)
        with self.assertRaisesRegex(ValueError, "expanded task limit"):
            plan([request], paths)
        alias = {**request, "value": paths[0]}
        q = plan([request, alias], paths[:10000])
        self.assertEqual(q["task_count"], 10000)
        self.assertEqual(q, plan([alias, request], list(reversed(paths[:10000]))))
        with self.assertRaisesRegex(ValueError, "expanded task limit"):
            plan([request, {**request, "value": "unmatched.h"}], paths[:10000])

    def test_duplicate_selectors_expand_once(self):
        request = {"isa": "any", "kind": "artifact", "value": "shift.h"}
        paths = ["a/shift.h", "b/shift.h"]
        with patch("tools.factory_intake.lookup_artifact", wraps=lookup_artifact) as lookup_calls:
            q = build_queue([request] * 10000, {}, paths, REGISTRY, {}, "runtime-a")
            lookup_calls.assert_called_once_with("shift.h", paths)
        self.assertEqual(q["requests"], 10000)
        self.assertEqual(q["task_count"], 2)
        self.assertTrue(all(t["selectors"] == ["shift.h"] for t in q["tasks"]))

class ArtifactQueueIndex(unittest.TestCase):
    class CountedPaths(list):
        scans = 0

        def __iter__(self):
            self.scans += 1
            return super().__iter__()

    def test_one_inventory_scan_preserves_exact_paths_and_basenames(self):
        paths = self.CountedPaths(["shift.h", "a/shift.h", "b/shift.h",
                                   "b/other.h", "dir/é.h", "a/shift.h"])
        requests = [{"isa": "any", "kind": "artifact", "value": v}
                    for v in ("shift.h", "a/shift.h", "b/other.h", "é.h",
                              "missing.h", "shift.h")]
        q = build_queue(requests, {}, paths, REGISTRY, {}, "runtime-a")
        self.assertEqual(paths.scans, 1)
        self.assertEqual(q["requests"], 6)
        self.assertEqual(q["task_count"], 6)
        self.assertEqual(q["runtime_admitted"], 0)
        self.assertEqual({item["target"]: item["selectors"] for item in q["tasks"]}, {
            "shift.h": ["shift.h"],
            "a/shift.h": ["a/shift.h", "shift.h"],
            "b/shift.h": ["shift.h"],
            "b/other.h": ["b/other.h"],
            "dir/é.h": ["é.h"],
            "missing.h": ["missing.h"],
        })
        self.assertEqual({item["target"]: item["status"] for item in q["tasks"]}["missing.h"],
                         "unknown")
        self.assertEqual(q, build_queue(list(reversed(requests)), {},
                                        list(reversed(paths)), REGISTRY, {}, "runtime-a"))

    def test_helper_only_does_not_index_artifacts(self):
        paths = self.CountedPaths(["a/shift.h"])
        q = build_queue([{"isa": "rv64", "kind": "helper", "value": "unknown"}],
                        {}, paths, REGISTRY, {}, "runtime-a")
        self.assertEqual(paths.scans, 0)
        self.assertEqual(q["task_count"], 1)


class FamilyIdentity(unittest.TestCase):
    def test_bad_family_ids_fail_before_io_in_all_modes(self):
        invalid = (None, False, 7, [], {}, "", " ", " padded", "trailing ")
        for ident in invalid + (REGISTRY["families"][1]["id"],):
            with self.subTest(ident=ident):
                registry = copy.deepcopy(REGISTRY)
                registry["families"][0]["id"] = ident
                with patch("tools.factory_intake.read") as read_file:
                    with self.assertRaisesRegex(ValueError, "family ID"):
                        audit(Path("."), Path("missing-archive"), registry)
                    read_file.assert_not_called()
                with self.assertRaisesRegex(ValueError, "family ID"):
                    lookup("66 c1 eb 04", registry)
                with self.assertRaisesRegex(ValueError, "family ID"):
                    build_queue([], {}, [], registry, {}, "runtime-a")
        self.assertEqual(lookup("66 c1 eb 04", REGISTRY), ["amd64.group2.immediate-register"])
        plan = build_queue([{"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"}],
                           {}, [], REGISTRY, {}, "runtime-a")
        self.assertEqual(plan["task_count"], 1)
        self.assertEqual(plan["runtime_admitted"], 0)

    def test_missing_family_id_and_wrong_container(self):
        for families in (None, {}, [None], [{}]):
            registry = {**REGISTRY, "families": families}
            with self.assertRaisesRegex(ValueError, "family (list|ID)"):
                lookup("90", registry)


class RegistrySchemaAndFamily(unittest.TestCase):
    def test_combined_preflight(self):
        malformed = [None, [], True, 1, {}, *({"schema": value, "families": []} for value in
                     (None, True, False, 1.0, "1", 0, 2, [], {}))]
        for registry in malformed:
            with self.subTest(registry=registry), patch("tools.factory_intake.read") as read_mock, patch("tools.factory_intake.subprocess.run") as run:
                with self.assertRaisesRegex(ValueError, "unknown registry schema"):
                    audit(Path("."), Path("archive"), registry)
                read_mock.assert_not_called()
                run.assert_not_called()
        for registry in ({"schema": 1}, {"schema": 1, "families": [{}]}):
            with self.subTest(registry=registry), patch("tools.factory_intake.read") as read_mock:
                with self.assertRaisesRegex(ValueError, "family (list|ID)"):
                    audit(Path("."), Path("archive"), registry)
                read_mock.assert_not_called()
        with patch("tools.factory_intake.read", side_effect=RuntimeError("read reached")) as read_mock:
            with self.assertRaisesRegex(RuntimeError, "read reached"):
                audit(Path("."), Path("archive"), {"schema": 1, "families": []})
            read_mock.assert_called_once_with(Path("archive/manifest.json"))


class FamilySelectors(unittest.TestCase):
    def test_malformed_selectors_refused_before_archive(self):
        cases = {
            "opcode": [None, {}, "c0", [], ["C0"], ["c"], ["gg"], [192], ["c0", "c0"], [[]]],
            "groups": [None, {}, "1", [], [True], [1.0], [-1], [8], [1, 1], [[]]],
        }
        for field, values in cases.items():
            for value in values:
                with self.subTest(field=field, value=value):
                    registry = copy.deepcopy(REGISTRY)
                    registry["families"][0][field] = value
                    with patch("tools.factory_intake.read") as reader:
                        with self.assertRaisesRegex(ValueError, "family (opcode|group) list"):
                            audit(Path("."), Path("unused"), registry)
                        reader.assert_not_called()
                    with self.assertRaisesRegex(ValueError, "family (opcode|group) list"):
                        lookup("66 c1 eb 04", registry)
                    with self.assertRaisesRegex(ValueError, "family (opcode|group) list"):
                        build_queue([], {}, [], registry, {}, "runtime-a")
        self.assertEqual(lookup("66 c1 eb 04", REGISTRY), ["amd64.group2.immediate-register"])
        self.assertEqual(lookup("90", {**REGISTRY, "families": []}), [])


class FamilyReportMetadata(unittest.TestCase):
    def test_refuse_invalid_reporting_metadata_before_archive(self):
        cases = {
            "candidate_prs": [None, {}, "1", 1, [True], [1.0], [0], [-1], [1, 1], [[]]],
            "admission": [None, 1, True, [], {}, "", " ", " padded", "trailing "],
        }
        for key, values in cases.items():
            for missing, value in [(False, v) for v in values] + [(True, None)]:
                with self.subTest(key=key, missing=missing, value=value):
                    registry = copy.deepcopy(REGISTRY)
                    if missing:
                        del registry["families"][0][key]
                    else:
                        registry["families"][0][key] = value
                    with patch("tools.factory_intake.read") as reader:
                        with self.assertRaisesRegex(ValueError, "family (candidate PR list|admission reason)"):
                            audit(Path("."), Path("unused"), registry)
                        reader.assert_not_called()
                    with self.assertRaisesRegex(ValueError, "family (candidate PR list|admission reason)"):
                        lookup("66 c1 eb 04", registry)
                    with self.assertRaisesRegex(ValueError, "family (candidate PR list|admission reason)"):
                        build_queue([], {}, [], registry, {}, "runtime-a")

    def test_valid_candidate_list_is_preserved_without_admission(self):
        req = {"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"}
        for prs in ([], [147], [147, 266]):
            registry = copy.deepcopy(REGISTRY)
            registry["families"][0]["candidate_prs"] = prs
            plan = build_queue([req], {}, [], registry, {}, "runtime-a")
            self.assertEqual(plan["tasks"][0]["candidate_prs"], prs)
            self.assertFalse(plan["tasks"][0]["runtime_admitted"])
            self.assertEqual(plan["runtime_admitted"], 0)


    def test_nonmatching_family_metadata_refused_before_selection(self):
        req = {"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"}
        self.assertEqual(lookup(req["value"], REGISTRY), [REGISTRY["families"][0]["id"]])
        self.assertEqual(build_queue([req], {}, [], REGISTRY, {}, "runtime-a")["task_count"], 1)
        cases = (
            ("candidate_prs", [None, [True], [1.0], [0], [1, 1], [[]]], "family candidate PR list"),
            ("admission", [None, False, "", " ", " padded", "trailing "], "family admission reason"),
        )
        for key, values, diagnostic in cases:
            for missing, value in [(False, v) for v in values] + [(True, None)]:
                with self.subTest(key=key, missing=missing, value=value):
                    registry = copy.deepcopy(REGISTRY)
                    if missing:
                        del registry["families"][1][key]
                    else:
                        registry["families"][1][key] = value
                    with patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.subprocess.run") as run:
                        with self.assertRaisesRegex(ValueError, diagnostic):
                            audit(Path("."), Path("unused"), registry, batch=[req])
                        reader.assert_not_called()
                        run.assert_not_called()
                    with self.assertRaisesRegex(ValueError, diagnostic):
                        lookup(req["value"], registry)
                    with self.assertRaisesRegex(ValueError, diagnostic):
                        build_queue([req], {}, [], registry, {}, "runtime-a")


    def test_distinct_matching_families_keep_separate_metadata(self):
        first = {"id": "synthetic.first", "opcode": ["c1"], "groups": [5],
                 "candidate_prs": [9, 2], "admission": "first reason"}
        second = {**first, "id": "synthetic.second", "candidate_prs": [],
                  "admission": "second reason"}
        registry = {"schema": 1, "source_commit": "synthetic-source",
                    "archive_commit": "synthetic-archive", "families": [first, second]}
        reqs = [{"isa": "amd64", "kind": "opcode", "value": value}
                for value in ("66 c1 eb 04", "66C1EB04", "66 c1 eb 05")]
        expected = None
        for order in ([first, second], [second, first]):
            with self.subTest(order=[family["id"] for family in order]):
                registry["families"] = order
                self.assertCountEqual(lookup(reqs[0]["value"], registry), [first["id"], second["id"]])
                plan = build_queue(reqs, {}, [], registry, {}, "runtime-a")
                self.assertEqual(plan["task_count"], 2)
                self.assertEqual(plan["runtime_admitted"], 0)
                self.assertEqual(len({task["id"] for task in plan["tasks"]}), 2)
                by_target = {task["target"]: task for task in plan["tasks"]}
                for family in (first, second):
                    task = by_target[family["id"]]
                    self.assertEqual(task["candidate_prs"], family["candidate_prs"])
                    self.assertEqual(task["evidence"], family)
                    self.assertEqual(task["selectors"], ["66c1eb04", "66c1eb05"])
                    self.assertEqual(task["status"], "candidate")
                    self.assertIs(task["runtime_admitted"], False)
                if expected is None:
                    expected = copy.deepcopy(plan)
                else:
                    self.assertEqual(plan, expected)

    def test_queue_detaches_input_metadata_and_task_identities(self):
        first = {"id": "synthetic.first", "opcode": ["c1"], "groups": [5],
                 "candidate_prs": [9, 2], "admission": "first reason"}
        second = {**first, "id": "synthetic.second", "candidate_prs": [7]}
        registry = {"schema": 1, "source_commit": "synthetic-source",
                    "archive_commit": "synthetic-archive", "families": [first, second]}
        req = {"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"}
        hashes = {"source/usir.c": "a" * 64}
        plan = build_queue([req], {}, [], registry, hashes, "runtime-a")
        baseline = copy.deepcopy(plan)
        self.assertEqual(plan["task_count"], 2)
        self.assertEqual(plan["runtime_admitted"], 0)
        first["candidate_prs"].append(11)
        first["groups"].append(6)
        hashes["source/usir.c"] = "b" * 64
        self.assertEqual(plan, baseline)
        task, sibling = plan["tasks"]
        sibling_before = copy.deepcopy(sibling)
        task["runtime_hashes"]["source/usir.c"] = "c" * 64
        task["evidence"]["groups"].append(7)
        task["candidate_prs"].append(12)
        self.assertEqual(sibling, sibling_before)
        self.assertEqual(hashes, {"source/usir.c": "b" * 64})
        self.assertEqual(first["groups"], [5, 6])
        self.assertEqual(first["candidate_prs"], [9, 2, 11])
        self.assertEqual(second["candidate_prs"], [7])
        fresh = build_queue([req], {}, [], registry, hashes, "runtime-a")
        self.assertTrue({t["id"] for t in fresh["tasks"]}.isdisjoint(t["id"] for t in baseline["tasks"]))

    def test_queue_validates_family_registry_once_per_batch(self):
        from tools.factory_intake import family_index
        first = {"id": "synthetic.first", "opcode": ["c1"], "groups": [5],
                 "candidate_prs": [9, 2], "admission": "first reason"}
        second = {**first, "id": "synthetic.second", "candidate_prs": []}
        registry = {"schema": 1, "source_commit": "synthetic-source",
                    "archive_commit": "synthetic-archive"}
        reqs = [{"isa": "amd64", "kind": "opcode", "value": value}
                for value in ("66 c1 eb 04", "66C1EB04", "66 c1 eb 05", "90")]
        for order in ([first, second], [second, first]):
            with self.subTest(order=[f["id"] for f in order]):
                registry["families"] = order
                with patch("tools.factory_intake.family_index", wraps=family_index) as validate:
                    plan = build_queue(reqs, {}, [], registry, {}, "runtime-a")
                    self.assertEqual(validate.call_count, 1)
                self.assertEqual(plan["task_count"], 3)
                self.assertEqual(plan["runtime_admitted"], 0)
                by_target = {task["target"]: task for task in plan["tasks"]}
                for family in order:
                    task = by_target[family["id"]]
                    self.assertEqual(task["selectors"], ["66c1eb04", "66c1eb05"])
                    self.assertEqual(task["evidence"], family)
                    self.assertEqual(task["status"], "candidate")
                self.assertEqual(by_target["90"]["selectors"], ["90"])
                self.assertEqual(by_target["90"]["status"], "unmapped")
                self.assertCountEqual(lookup(reqs[0]["value"], registry), [f["id"] for f in order])
                invalid = copy.deepcopy(registry)
                invalid["families"][1]["groups"] = [8]
                with self.assertRaisesRegex(ValueError, "family group list"):
                    build_queue(reqs, {}, [], invalid, {}, "runtime-a")
                with self.assertRaisesRegex(ValueError, "family group list"):
                    lookup("90", invalid)


class SelectorPreflightIntegration(unittest.TestCase):
    def test_direct_selectors_refused_before_archive_access(self):
        root = Path("unused")
        for kind, values in [
            ("helper", ["", "\0", "x\0y", "x" * 4097, 5]),
            ("artifact", ["", "\0", "a/\0b", "/a", "a//b", "a/../b", "a/.", "a/", 5]),
        ]:
            for value in values:
                with self.subTest(kind=kind, value=repr(value)[:100]):
                    with patch("tools.factory_intake.read") as read_archive, \
                         patch("tools.factory_intake.subprocess.run") as git_run:
                        with self.assertRaisesRegex(ValueError, "invalid " + kind + " query"):
                            audit(root, root, REGISTRY, **{kind: value})
                        read_archive.assert_not_called()
                        git_run.assert_not_called()

    def test_batch_selectors_refused_before_archive_access(self):
        root = Path("unused")
        for isa, kind, value in [
            ("rv64", "helper", "x\0y"), ("any", "artifact", "a/\0b"),
            ("any", "artifact", "/a"), ("any", "artifact", "a//b"),
        ]:
            with self.subTest(kind=kind, value=value):
                req = {"isa": isa, "kind": kind, "value": value}
                with patch("tools.factory_intake.read") as read_archive, \
                     patch("tools.factory_intake.subprocess.run") as git_run:
                    with self.assertRaisesRegex(ValueError, "invalid " + kind + " query"):
                        audit(root, root, REGISTRY, batch=[req])
                    read_archive.assert_not_called()
                    git_run.assert_not_called()
                with self.assertRaisesRegex(ValueError, "invalid " + kind + " query"):
                    build_queue([req], {}, [], REGISTRY, {}, "runtime-a")

    def test_valid_discovery_preserved(self):
        self.assertEqual(lookup_helper("future_helper", {})["status"], "unknown")
        self.assertEqual(lookup_artifact("é.h", ["source/é.h"])[0]["path"], "source/é.h")
        self.assertEqual(normalize_selector("rv64", "helper", "x" * 4096), "x" * 4096)
        self.assertEqual(normalize_selector("any", "artifact", "a/é.h"), "a/é.h")
        root = Path("unused")
        for kwargs in [{"helper": "future_helper"}, {"artifact": "source/é.h"},
                       {"batch": [{"isa": "rv64", "kind": "helper", "value": "future_helper"}]}]:
            with patch("tools.factory_intake.read", side_effect=RuntimeError("archive boundary")) as read_archive:
                with self.assertRaisesRegex(RuntimeError, "archive boundary"):
                    audit(root, root, REGISTRY, **kwargs)
                read_archive.assert_called_once()


class DirectSelectorBoundsIntegration(unittest.TestCase):
    def test_invalid_direct_selectors_never_read(self):
        from tools.factory_intake import main
        cases = {
            "opcode": ["", " ", "zz", "0", "90" * 16, " " * 4095 + "90", "０１", "0x90"],
            "helper": ["", "x" * 4097, "x\0y"],
            "artifact": ["", "x" * 4097, "é" * 4097, "/a", "a/../b", "a/\0b"],
        }
        for kind, values in cases.items():
            for value in values:
                with self.subTest(kind=kind, value=repr(value)[:40]), \
                     patch("sys.argv", ["factory", "--archive", "unused", "--batch", "unused", "--" + kind, value]), \
                     patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.read_batch") as batch, \
                     patch("tools.factory_intake.audit") as auditor, patch("tools.factory_intake.lookup") as matcher, \
                     patch("sys.stderr"):
                    with self.assertRaises(SystemExit) as exc:
                        main()
                    self.assertEqual(exc.exception.code, 2)
                    for boundary in (reader, batch, auditor, matcher):
                        boundary.assert_not_called()

    def test_valid_direct_selectors_keep_discovery(self):
        from tools.factory_intake import main
        for raw, canonical in [("66 C1 EB 04", "66c1eb04"), (" " * 4094 + "90", "90"), ("90" * 15, "90" * 15)]:
            helper, artifact = "h" * 4096, "é" * 4096
            with self.subTest(raw=raw[:40]), \
                 patch("sys.argv", ["factory", "--archive", "unused", "--opcode", raw, "--helper", helper, "--artifact", artifact]), \
                 patch("tools.factory_intake.read", return_value={}) as reader, \
                 patch("tools.factory_intake.audit", return_value={}) as auditor, \
                 patch("tools.factory_intake.lookup", return_value=[]) as matcher, patch("builtins.print") as output:
                main()
                reader.assert_called_once()
                auditor.assert_called_once()
                self.assertEqual(auditor.call_args.args[3:5], (helper, artifact))
                matcher.assert_called_once_with(canonical, {})
                self.assertEqual(json.loads(output.call_args.args[0]), {"matches": []})

    def test_normalization_limits_without_cli(self):
        for bad in (None, True, 1, [], {}, b"90", "", " " * 4095 + "90"):
            with self.subTest(bad=repr(bad)[:40]):
                with self.assertRaisesRegex(ValueError, "opcode query length or type"):
                    normalize_selector("amd64", "opcode", bad)
        for bad in ("x" * 4097, "é" * 4097):
            with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                normalize_selector("any", "artifact", bad)
            with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                lookup_artifact(bad, [])
        for good in ("x" * 4096, "é" * 4096, "folder/имя с пробелом"):
            self.assertEqual(normalize_selector("any", "artifact", good), good)
            self.assertEqual(lookup_artifact(good, [good])[0]["path"], good)


class BatchPreflightIntegration(unittest.TestCase):
    def test_bad_batch_before_registry(self):
        from tools.factory_intake import main
        for isa, kind, value in (("rv64", "opcode", "90"), ("amd64", "opcode", "zz"),
                                 ("amd64", "opcode", "90" * 16), ("any", "artifact", "../bad"),
                                 ("rv64", "helper", "x\0y")):
            requests = [{"isa": "rv64", "kind": "helper", "value": "known"},
                        {"isa": isa, "kind": kind, "value": value}]
            with self.subTest(isa=isa, kind=kind, value=value), \
                 patch("sys.argv", ["factory", "--archive", "unused", "--batch", "unused"]), \
                 patch("tools.factory_intake.read_batch", return_value=requests) as batch, \
                 patch("tools.factory_intake.read") as reader, patch("tools.factory_intake.audit") as auditor, \
                 patch("sys.stderr"):
                with self.assertRaises(SystemExit) as exc:
                    main()
                self.assertEqual(exc.exception.code, 2)
                batch.assert_called_once_with(Path("unused"))
                reader.assert_not_called()
                auditor.assert_not_called()

    def test_valid_batch_retains_original_selectors_and_order(self):
        from tools.factory_intake import main
        requests = [{"isa": "amd64", "kind": "opcode", "value": "66 C1 EB 04"},
                    {"isa": "any", "kind": "artifact", "value": "folder/имя с пробелом"}]
        for selectors in ([], requests):
            order = []
            with self.subTest(selectors=selectors), \
                 patch("sys.argv", ["factory", "--archive", "unused", "--batch", "unused", "--all-helpers"]), \
                 patch("tools.factory_intake.read_batch", side_effect=lambda p: order.append("batch") or selectors) as batch, \
                 patch("tools.factory_intake.read", side_effect=lambda p: order.append("registry") or {}) as reader, \
                 patch("tools.factory_intake.audit", return_value={}) as auditor, patch("builtins.print"):
                main()
                self.assertEqual(order, ["batch", "registry"])
                batch.assert_called_once_with(Path("unused"))
                reader.assert_called_once()
                auditor.assert_called_once_with(Path("."), Path("unused"), {}, None, None, selectors, True)


class BatchReadFailure(unittest.TestCase):
    def test_batch_io_failure_before_registry_and_valid_retry(self):
        import io
        from tools.factory_intake import main
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            missing = root / "private-missing.json"
            directory = root / "private-directory"
            directory.mkdir()
            valid = root / "valid.json"
            requests = [{"isa": "amd64", "kind": "opcode", "value": "66 C1 EB 04"}]
            valid.write_text(json.dumps(requests), encoding="utf-8")
            for path in (missing, directory):
                with self.subTest(path=path.name), \
                     patch("sys.argv", ["factory", "--archive", "unused", "--batch", str(path)]), \
                     patch("tools.factory_intake.read") as reader, \
                     patch("tools.factory_intake.audit") as auditor, \
                     patch("sys.stdout", new_callable=io.StringIO) as stdout, \
                     patch("sys.stderr", new_callable=io.StringIO) as stderr:
                    with self.assertRaises(SystemExit) as exc:
                        main()
                    self.assertEqual(exc.exception.code, 2)
                    self.assertEqual(stdout.getvalue(), "")
                    self.assertTrue(stderr.getvalue().endswith("error: unreadable batch file\n"))
                    self.assertNotIn(str(path), stderr.getvalue())
                    reader.assert_not_called()
                    auditor.assert_not_called()
                with patch("sys.argv", ["factory", "--archive", "unused", "--batch", str(valid)]), \
                     patch("tools.factory_intake.read", return_value={}) as reader, \
                     patch("tools.factory_intake.audit", return_value={}) as auditor, \
                     patch("sys.stdout", new_callable=io.StringIO) as stdout:
                    main()
                    reader.assert_called_once()
                    auditor.assert_called_once_with(Path("."), Path("unused"), {}, None, None, requests, False)
                    self.assertEqual(json.loads(stdout.getvalue()), {})


class BatchEncodingFailure(unittest.TestCase):
    def test_invalid_utf8_is_refused_before_registry_and_valid_unicode_is_retained(self):
        import io
        from tools.factory_intake import main
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            argv = ["factory", "--archive", "unused", "--batch", str(path)]
            prefix = b'[{"isa":"any","kind":"artifact","value":"'
            suffix = b'"}]'
            for invalid in (b'\xff', b'\xc0\xaf', b'\xed\xa0\x80',
                            b'\xf4\x90\x80\x80', b'\xe2\x82'):
                path.write_bytes(prefix + invalid + suffix)
                with self.subTest(invalid=invalid), \
                     patch("sys.argv", argv), \
                     patch("tools.factory_intake.read") as reader, \
                     patch("tools.factory_intake.audit") as auditor, \
                     patch("sys.stdout", new_callable=io.StringIO) as stdout, \
                     patch("sys.stderr", new_callable=io.StringIO) as stderr:
                    with self.assertRaises(SystemExit) as exc:
                        main()
                    self.assertEqual(exc.exception.code, 2)
                    self.assertEqual(stdout.getvalue(), "")
                    self.assertTrue(stderr.getvalue().endswith("error: batch file must be valid UTF-8\n"))
                    reader.assert_not_called()
                    auditor.assert_not_called()
            requests = [{"isa": "any", "kind": "artifact", "value": "src/é.txt"}]
            path.write_text(json.dumps(requests, ensure_ascii=False), encoding="utf-8")
            with patch("sys.argv", argv), \
                 patch("tools.factory_intake.read", return_value={}) as reader, \
                 patch("tools.factory_intake.audit", return_value={}) as auditor, \
                 patch("sys.stdout", new_callable=io.StringIO) as stdout:
                main()
                reader.assert_called_once()
                auditor.assert_called_once_with(Path("."), Path("unused"), {}, None, None, requests, False)
                self.assertEqual(json.loads(stdout.getvalue()), {})



class BatchUnicodeScalars(unittest.TestCase):
    def test_escaped_unpaired_surrogates_refused_before_registry(self):
        import io
        from tools.factory_intake import main
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            argv = ["factory", "--archive", "unused", "--batch", str(path)]
            for key in ("isa", "kind", "value"):
                for invalid in ("\ud800", "\udbff", "\udc00", "\udfff", "\udc00\ud800"):
                    req = {"isa": "any", "kind": "artifact", "value": "src/ok.txt"}
                    req[key] += invalid
                    path.write_text(json.dumps([req]), encoding="utf-8")
                    with self.subTest(key=key, invalid=repr(invalid)), \
                         patch("sys.argv", argv), \
                         patch("tools.factory_intake.read") as reader, \
                         patch("tools.factory_intake.audit") as auditor, \
                         patch("sys.stdout", new_callable=io.StringIO) as stdout, \
                         patch("sys.stderr", new_callable=io.StringIO) as stderr:
                        with self.assertRaises(SystemExit) as exc:
                            main()
                        self.assertEqual(exc.exception.code, 2)
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertTrue(stderr.getvalue().endswith(
                            "error: batch request strings must contain valid Unicode scalar values\n"))
                        reader.assert_not_called()
                        auditor.assert_not_called()
            request = {"isa": "any", "kind": "artifact", "value": "src/\U0001f680.txt"}
            for ensure_ascii in (False, True):
                path.write_text(json.dumps([request], ensure_ascii=ensure_ascii), encoding="utf-8")
                self.assertEqual(read_batch(path), [request])


class DirectUnicodeScalars(unittest.TestCase):
    def test_direct_selectors_refuse_surrogates_before_io(self):
        import io
        from tools.factory_intake import main, normalize_selector
        for isa, kind in (("rv64", "helper"), ("any", "artifact")):
            for invalid in ("\ud800", "\udbff", "\udc00", "\udfff", "\udc80", "\udcff", "\udc00\ud800"):
                value = "prefix" + invalid
                with self.subTest(kind=kind, value=repr(value)), \
                     patch("sys.argv", ["factory", "--archive", "unused", "--batch", "unused", "--" + kind, value]), \
                     patch("tools.factory_intake.read") as reader, \
                     patch("tools.factory_intake.read_batch") as batch, \
                     patch("tools.factory_intake.audit") as auditor, \
                     patch("sys.stdout", new_callable=io.StringIO) as stdout, \
                     patch("sys.stderr", new_callable=io.StringIO) as stderr:
                    with self.assertRaises(ValueError):
                        normalize_selector(isa, kind, value)
                    with self.assertRaises(SystemExit) as exc:
                        main()
                    self.assertEqual(exc.exception.code, 2)
                    self.assertTrue(stderr.getvalue().endswith("error: invalid " + kind + " query\n"))
                    self.assertEqual(stdout.getvalue(), "")
                    for boundary in (reader, batch, auditor):
                        boundary.assert_not_called()
            for value in ("é", "name-\U0001f680"):
                with self.subTest(kind=kind, value=value), \
                     patch("sys.argv", ["factory", "--archive", "unused", "--" + kind, value]), \
                     patch("tools.factory_intake.read", return_value={}) as reader, \
                     patch("tools.factory_intake.audit", return_value={}) as auditor, \
                     patch("builtins.print") as output:
                    self.assertEqual(normalize_selector(isa, kind, value), value)
                    main()
                    reader.assert_called_once()
                    helper, artifact = (value, None) if kind == "helper" else (None, value)
                    auditor.assert_called_once_with(Path("."), Path("unused"), {}, helper, artifact, None, False)
                    self.assertEqual(json.loads(output.call_args.args[0]), {})


class BatchByteEncodingPrecedence(unittest.TestCase):
    def test_byte_limit_precedes_utf8_decoding_and_allows_retry(self):
        requests = [{"isa": "any", "kind": "artifact", "value": "é/🚀"}]
        valid = json.dumps(requests, ensure_ascii=False).encode("utf-8")
        limit = len(valid)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for offset in (0, limit // 2, limit - 1):
                malformed = valid[:offset] + b"\xff" + valid[offset + 1:]
                for suffix, diagnostic in ((b"", "batch file must be valid UTF-8"),
                                           (b" ", "batch file exceeds byte limit")):
                    with self.subTest(offset=offset, suffix=suffix), \
                         patch("tools.factory_intake.MAX_BATCH_BYTES", limit), \
                         patch("tools.factory_intake.json.loads", side_effect=AssertionError("parser reached")) as parser:
                        path.write_bytes(malformed + suffix)
                        with self.assertRaises(ValueError) as error:
                            read_batch(path)
                        self.assertEqual(str(error.exception), diagnostic)
                        parser.assert_not_called()
                path.write_bytes(valid)
                with patch("tools.factory_intake.MAX_BATCH_BYTES", limit):
                    self.assertEqual(read_batch(path), requests)


class BatchEncodingContract(unittest.TestCase):
    def test_batch_requires_utf8_without_bom(self):
        requests = [{"isa": "any", "kind": "artifact", "value": "é/🚀"}]
        document = json.dumps(requests, ensure_ascii=False)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for encoding in ("utf-8-sig", "utf-16", "utf-16-le", "utf-16-be", "utf-32", "utf-32-le", "utf-32-be"):
                with self.subTest(encoding=encoding):
                    path.write_bytes(document.encode(encoding))
                    with self.assertRaises(ValueError):
                        read_batch(path)
                    path.write_bytes(document.encode("utf-8"))
                    self.assertEqual(read_batch(path), requests)


class SelectorScalarLength(unittest.TestCase):
    def test_unicode_scalar_limit_matches_direct_and_batch_selectors(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            for isa, kind in (("rv64", "helper"), ("any", "artifact")):
                for char in ("é", "界", "🚀"):
                    for length in (4095, 4096, 4097):
                        value = char * length
                        request = {"isa": isa, "kind": kind, "value": value}
                        with self.subTest(isa=isa, char=char, length=length, mode="direct"):
                            if length <= 4096:
                                self.assertEqual(normalize_selector(isa, kind, value), value)
                            else:
                                with self.assertRaises(ValueError):
                                    normalize_selector(isa, kind, value)
                        for escaped in (False, True):
                            with self.subTest(isa=isa, char=char, length=length, escaped=escaped):
                                path.write_text(json.dumps([request], ensure_ascii=escaped), encoding="utf-8")
                                if length <= 4096:
                                    self.assertEqual(read_batch(path), [request])
                                else:
                                    with self.assertRaisesRegex(ValueError, "^request value$"):
                                        read_batch(path)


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

    def test_duplicate_evidence_field_diagnostic_is_bounded(self):
        from tools.factory_intake import read
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            key = "PRIVATE-SYNTHETIC-" + "x" * 10000
            path.write_text("{" + json.dumps(key) + ":1," + json.dumps(key) + ":2}", encoding="utf-8")
            with self.assertRaises(ValueError) as exc:
                read(path)
            self.assertEqual(str(exc.exception), "duplicate evidence field")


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


class EvidenceFileEncoding(unittest.TestCase):
    def test_strict_utf8_evidence_and_recovery(self):
        from tools.factory_intake import read
        expected = {"name": "é界🚀", "schema": 1}
        document = json.dumps(expected, ensure_ascii=False)
        valid = document.encode("utf-8")
        invalid = [(encoding, document.encode(encoding)) for encoding in
                   ("utf-8-sig", "utf-16", "utf-16-le", "utf-16-be",
                    "utf-32", "utf-32-le", "utf-32-be")]
        invalid += [("malformed UTF-8 " + str(i), b'{"name":"' + raw + b'","schema":1}')
                    for i, raw in enumerate((b'\x80', b'\xc0\xaf', b'\xed\xa0\x80',
                                             b'\xf4\x90\x80\x80', b'\xe2\x82'))]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "evidence.json"
            for name, raw in invalid:
                with self.subTest(encoding=name):
                    path.write_bytes(raw)
                    with self.assertRaises(ValueError):
                        read(path)
                    self.assertEqual(path.read_bytes(), raw)
                    path.write_bytes(valid)
                    self.assertEqual(read(path), expected)
                    self.assertEqual(path.read_bytes(), valid)


class IntakeGitIsolation(unittest.TestCase):
    def test_ambient_git_environment_cannot_redirect_archive(self):
        import os
        import subprocess
        from tools.factory_intake import git, git_environment, git_output, init_archive_repo
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, other, dest = (root / name for name in ("source", "other", "destination"))
            for repo, name in ((source, "source.txt"), (other, "other.txt")):
                repo.mkdir()
                subprocess.run(["git", "init", "-q", "--template=", str(repo)],
                               check=True, env=git_environment())
                (repo / name).write_text(name, encoding="utf-8")
                git(repo, "add", name)
                git(repo, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                    "commit", "-qm", "fixture")
            commit = git(source, "rev-parse", "HEAD")
            other_head = git(other, "rev-parse", "HEAD")
            self.assertNotEqual(commit, other_head)
            other_config = (other / ".git" / "config").read_bytes()
            bundle = root / "fixture.bundle"
            git(source, "bundle", "create", str(bundle), "HEAD")
            bad_config = root / "malformed.cfg"
            bad_config.write_text("[invalid\n", encoding="utf-8")
            attacks = (
                {"GIT_DIR": str(other / ".git"), "GIT_WORK_TREE": str(other)},
                {"GIT_CONFIG_GLOBAL": str(bad_config), "GIT_CONFIG_SYSTEM": str(bad_config)},
                {"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "invalid", "GIT_CONFIG_VALUE_0": "x"},
            )
            for i, inherited in enumerate(attacks):
                with self.subTest(inherited=inherited), patch.dict(os.environ, inherited):
                    target = dest / str(i)
                    target.parent.mkdir(exist_ok=True)
                    self.assertEqual(git(source, "rev-parse", "HEAD"), commit)
                    init_archive_repo(target)
                    git(target, "bundle", "verify", str(bundle))
                    git(target, "bundle", "unbundle", str(bundle))
                    self.assertEqual(git(target, "rev-parse", commit + "^{tree}"),
                                     git(source, "rev-parse", "HEAD^{tree}"))
                    self.assertEqual(git_output(target, "ls-tree", "-r", "--name-only", "-z", commit,
                                                text=False), b"source.txt\x00")
                    self.assertTrue((target / "objects").is_dir())
                    self.assertTrue(all(os.environ[k] == v for k, v in inherited.items()))
                self.assertEqual(git(other, "rev-parse", "HEAD"), other_head)
                self.assertEqual((other / ".git" / "config").read_bytes(), other_config)
                self.assertEqual((other / "other.txt").read_text(encoding="utf-8"), "other.txt")
