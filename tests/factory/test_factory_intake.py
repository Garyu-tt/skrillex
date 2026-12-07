# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import hashlib
import json
import unittest
import tempfile
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, build_queue, read_batch, audit, read_pinned, snapshot_bundle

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
                        '[{"isa":"rv64","kind":"helper","value":"a","value":"b"}]'):
                with self.subTest(raw=raw):
                    path.write_text(raw, encoding="utf-8")
                    with self.assertRaises(ValueError):
                        read_batch(path)


class IntakeEvidence(unittest.TestCase):
    def test_pinned_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("manifest.json", "coverage.json", "r61-shift-summary.json"):
                path = Path(tmp) / name
                data = b'{"value":1}'
                expected = hashlib.sha256(data).hexdigest()
                path.write_bytes(data)
                self.assertEqual(read_pinned(path, expected), {"value": 1})
                for changed in (data + b" ", b'{"value":2}', b'not json'):
                    with self.subTest(name=name, changed=changed):
                        path.write_bytes(changed)
                        with self.assertRaisesRegex(ValueError, name.replace(".", r"\.") + " hash"):
                            read_pinned(path, expected)

    def test_audit_rejects_unpinned_manifest_before_bundle(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp)
            (archive / "manifest.json").write_text("{}", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, r"manifest\.json hash"):
                audit(archive, archive, REGISTRY)

    def test_bundle_snapshot_is_independent_of_source_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, copy_path = root / "source.bundle", root / "copy.bundle"
            data = b"a" * (1024 * 1024) + b"tail"
            expected = hashlib.sha256(data).hexdigest()
            source.write_bytes(data)
            self.assertEqual(snapshot_bundle(source, copy_path, expected), copy_path)
            source.write_bytes(b"replacement")
            self.assertEqual(copy_path.read_bytes(), data)
            with self.assertRaisesRegex(ValueError, "bundle hash"):
                snapshot_bundle(source, root / "bad.bundle", expected)
            with self.assertRaises(FileExistsError):
                snapshot_bundle(source, copy_path, expected)
            self.assertEqual(copy_path.read_bytes(), data)


class CoherentRuntimeHashes(unittest.TestCase):
    def test_audit_reuses_runtime_hash_observations(self):
        import tools.factory_intake as module
        from unittest.mock import patch
        rule = {"id": "family-a", "receipt": "proof.json", "receipt_sha256": "proof",
                "templates": 1, "logical_sha256": "logical", "candidate_prs": [], "admission": "pending"}
        registry = {"schema": 1, "source_commit": "source", "source_tree": "tree", "bundle_sha256": "bundle",
                    "source_license": "license", "archive_commit": "archive", "manifest_sha256": "manifest",
                    "coverage_sha256": "coverage", "families": [rule, dict(rule, id="family-b")]}
        manifest = dict(registry, kind="immutable_factory_archive_not_runtime", source_history_commits=1,
                        coverage={"qualified": 0, "catalog": 0, "remaining": 0})
        coverage = {"schema": 1, "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
                    "catalog_helpers": 0, "qualified_names": 0, "remaining_count": 0,
                    "qualified": {}, "remaining": [], "evidence": []}
        proof = {"metadata": {"counts": {"model_proven": 1}, "logical_sha256": "logical",
                              "usir_semantics_sha256": "usir-1", "native_emitter_sha256": "emit-1"}, "blocked": []}
        evidence = {"manifest.json": manifest, "coverage.json": coverage, "proof.json": proof}
        counts = {}
        def changing_sha(path):
            name = path.name
            counts[name] = counts.get(name, 0) + 1
            return ("usir" if name == "usir.c" else "emit") + "-" + str(counts[name])
        def fake_git(path, *args):
            if args[0] == "rev-list": return "1"
            if args[0] == "rev-parse": return "runtime" if args[1] == "HEAD" else "tree"
            return ""
        with patch.object(module, "read_pinned", side_effect=lambda path, expected: evidence[path.name]), \
             patch.object(module, "snapshot_bundle", side_effect=lambda source, dest, expected: dest), \
             patch.object(module, "git", side_effect=fake_git), \
             patch.object(module.subprocess, "run"), \
             patch.object(module.subprocess, "check_output", return_value=b"source/file.c\0"), \
             patch.object(module, "sha", side_effect=changing_sha):
            report = audit(Path("."), Path("archive"), registry,
                           batch=[{"isa": "rv64", "kind": "helper", "value": "unknown"}])
        self.assertEqual(counts, {"usir.c": 1, "aarch64_emit.c": 1})
        hashes = report["queue"]["tasks"][0]["runtime_hashes"]
        for family in report["families"]:
            self.assertEqual(hashes, {path: record["runtime"] for path, record in family["backend_hashes"].items()})
            self.assertTrue(all(record["exact"] for record in family["backend_hashes"].values()))


class QueueHeadStability(unittest.TestCase):
    def test_head_change_is_refused_and_nonqueue_audit_needs_no_head(self):
        import tools.factory_intake as module
        from unittest.mock import patch
        registry = {"schema": 1, "source_commit": "source", "source_tree": "tree",
                    "bundle_sha256": "bundle", "source_license": "license",
                    "archive_commit": "archive", "manifest_sha256": "manifest",
                    "coverage_sha256": "coverage", "families": []}
        manifest = dict(registry, kind="immutable_factory_archive_not_runtime",
                        source_history_commits=1,
                        coverage={"qualified": 0, "catalog": 0, "remaining": 0})
        coverage = {"schema": 1, "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
                    "catalog_helpers": 0, "qualified_names": 0, "remaining_count": 0,
                    "qualified": {}, "remaining": [], "evidence": []}
        evidence = {"manifest.json": manifest, "coverage.json": coverage}
        for options in ({"batch": []}, {"all_helpers": True}, {}):
            for changed in (False, True):
                with self.subTest(options=options, changed=changed):
                    observations = []
                    def fake_git(path, *args):
                        if args == ("rev-parse", "HEAD"):
                            observations.append("head")
                            return "runtime-b" if changed and observations.count("head") == 2 else "runtime-a"
                        if args[0] == "rev-list": return "1"
                        if args[0] == "rev-parse": return "tree"
                        return ""
                    def backend_sha(path):
                        observations.append("hash")
                        return "backend-hash"
                    with patch.object(module, "read_pinned", side_effect=lambda path, expected: evidence[path.name]), \
                         patch.object(module, "snapshot_bundle", side_effect=lambda source, dest, expected: dest), \
                         patch.object(module, "git", side_effect=fake_git), \
                         patch.object(module.subprocess, "run"), \
                         patch.object(module.subprocess, "check_output", return_value=b"source/file.c\0"), \
                         patch.object(module, "sha", side_effect=backend_sha):
                        if options and changed:
                            with self.assertRaisesRegex(ValueError, "runtime HEAD changed"):
                                audit(Path("."), Path("archive"), registry, **options)
                        else:
                            result = audit(Path("."), Path("archive"), registry, **options)
                            self.assertEqual("queue" in result, bool(options))
                        self.assertEqual(observations, ["head", "hash", "hash", "head"] if options else [])


class RepeatedSelectors(unittest.TestCase):
    def test_repeated_selectors_expand_once_and_preserve_receipt(self):
        import tools.factory_intake as module
        from unittest.mock import patch
        requests = [
            {"isa": "any", "kind": "artifact", "value": "shift_h"},
            {"isa": "any", "kind": "artifact", "value": "source/shift_h"},
            {"isa": "rv64", "kind": "helper", "value": "shift_h"},
            {"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"},
            {"isa": "amd64", "kind": "opcode", "value": "66C1EB04"},
        ]
        paths = ["source/shift_h", "other/shift_h"]
        def plan(items):
            return build_queue(items, {}, paths, REGISTRY, {"source/usir.c": "abc"}, "runtime")
        expected = plan(requests)
        expected["requests"] = 10000
        with patch.object(module, "lookup_artifact", wraps=lookup_artifact) as artifact, \
             patch.object(module, "lookup_helper", wraps=lookup_helper) as helper, \
             patch.object(module, "lookup", wraps=lookup) as opcode:
            self.assertEqual(plan(requests * 2000), expected)
            self.assertEqual((artifact.call_count, helper.call_count, opcode.call_count), (2, 1, 2))
        self.assertEqual(plan(list(reversed(requests * 2000))), expected)
        self.assertEqual(expected["task_count"], 4)
        self.assertTrue(all(not task["runtime_admitted"] for task in expected["tasks"]))
        for invalid in ({"isa": "any", "kind": "artifact", "value": "../shift_h"},
                        {"isa": "any", "kind": "artifact", "value": "shift_h", "extra": 1},
                        {"isa": "amd64", "kind": "opcode", "value": "zz"}):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                plan(requests * 1999 + [invalid])
        with self.assertRaisesRegex(ValueError, "batch size"):
            plan(requests * 2000 + [requests[0]])
