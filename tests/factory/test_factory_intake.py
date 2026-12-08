# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import hashlib
import json
import unittest
from unittest.mock import patch
import tempfile
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, build_queue, read_batch, artifact_query_index, lookup_indexed_artifact, audit, read_pinned, snapshot_bundle, validate_manifest_counts, validate_shift_counts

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

    def test_audit_refuses_malformed_coverage_before_bundle(self):
        from unittest.mock import patch
        registry = {"schema": 1, "source_commit": "c", "source_tree": "t",
                    "bundle_sha256": "b", "source_license": "GPL-3.0-or-later",
                    "manifest_sha256": "m", "coverage_sha256": "v"}
        receipt = {**registry, "kind": "immutable_factory_archive_not_runtime"}
        for malformed in (None, [], {}, {"scope": self.coverage["scope"]}):
            with self.subTest(coverage=malformed), \
                 patch("tools.factory_intake.read_pinned", side_effect=[receipt, malformed]), \
                 patch("tools.factory_intake.snapshot_bundle") as snapshot:
                with self.assertRaisesRegex(ValueError, "coverage document"):
                    audit(Path("."), Path("archive"), registry)
                snapshot.assert_not_called()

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

    def test_queue_provenance_is_detached(self):
        evidence = {"revision": "R112", "evidence": {"manifest_sha256": "a" * 64},
                    "status": "factory_qualified"}
        index = {"fadd_d": evidence, "fsub_d": evidence}
        hashes = {"source/usir.c": "abc"}
        requests = [{"isa": "rv64", "kind": "helper", "value": n} for n in index]
        plan = build_queue(requests, index, [], REGISTRY, hashes, "head")
        saved = copy.deepcopy(plan)
        hashes["source/usir.c"] = "changed"
        evidence["evidence"]["manifest_sha256"] = "b" * 64
        self.assertEqual(plan, saved)

    def test_sibling_task_provenance_is_detached(self):
        evidence = {"revision": "R112", "evidence": {"manifest_sha256": "a" * 64},
                    "status": "factory_qualified"}
        index = {"fadd_d": evidence, "fsub_d": evidence}
        hashes = {"source/usir.c": "abc"}
        requests = [{"isa": "rv64", "kind": "helper", "value": n} for n in index]
        plan = build_queue(requests, index, [], REGISTRY, hashes, "head")
        a, b = plan["tasks"]
        saved = copy.deepcopy(b)
        a["runtime_hashes"]["source/usir.c"] = "changed"
        a["evidence"]["evidence"]["manifest_sha256"] = "b" * 64
        self.assertEqual(b, saved)
        self.assertEqual(hashes, {"source/usir.c": "abc"})
        self.assertEqual(evidence["evidence"]["manifest_sha256"], "a" * 64)

    def test_mixed_queue_family_provenance_and_identity(self):
        registry = copy.deepcopy(REGISTRY)
        hashes = {"source/usir.c": "abc"}
        evidence = {"status": "factory_qualified", "evidence": {"manifest_sha256": "a" * 64}}
        index = {"fadd_d": evidence, "fsub_d": evidence}
        paths = ["a/shift.h", "b/shift.h"]
        requests = [{"isa": "rv64", "kind": "helper", "value": n} for n in index] + [
            {"isa": "amd64", "kind": "opcode", "value": "66 c1 eb 04"},
            {"isa": "any", "kind": "artifact", "value": "shift.h"},
            {"isa": "any", "kind": "artifact", "value": "a/shift.h"},
        ]
        plan = build_queue(requests, index, paths, registry, hashes, "head")
        self.assertEqual(plan, build_queue(list(reversed(requests)), index, paths, registry, hashes, "head"))
        self.assertEqual(plan["task_count"], 5)
        self.assertTrue(all(not t["runtime_admitted"] for t in plan["tasks"]))
        saved = copy.deepcopy(plan)
        hashes["source/usir.c"] = "changed"
        evidence["evidence"]["manifest_sha256"] = "b" * 64
        next(f for f in registry["families"] if f["id"] == "amd64.group2.immediate-register")["candidate_prs"].append(999999)
        self.assertEqual(plan, saved)
        helpers = [t for t in plan["tasks"] if t["kind"] == "helper"]
        family = next(t for t in plan["tasks"] if t["kind"] == "family")
        sibling = copy.deepcopy(helpers[1])
        helpers[0]["evidence"]["evidence"]["manifest_sha256"] = "c" * 64
        helpers[0]["runtime_hashes"]["source/usir.c"] = "other"
        self.assertEqual(helpers[1], sibling)
        self.assertEqual(family["runtime_hashes"]["source/usir.c"], "abc")
        self.assertNotIn(999999, family["candidate_prs"])
        self.assertNotIn(999999, family["evidence"]["candidate_prs"])
        for task in saved["tasks"]:
            identity = {k: task[k] for k in ("isa", "kind", "target", "source_commit",
                                           "archive_commit", "runtime_hashes", "runtime_commit")}
            self.assertEqual(task["id"], hashlib.sha256(json.dumps(
                identity, sort_keys=True, separators=(",", ":")).encode()).hexdigest())

    def test_fail_closed_requests(self):
        for request in ({"isa": "amd64", "kind": "helper", "value": "fadd_d"},
                        {"isa": "amd64", "kind": "opcode", "value": "zz"},
                        {"isa": "amd64", "kind": "opcode", "value": "90" * 16},
                        {"isa": "rv64", "kind": "helper", "value": "fadd_d", "admit": True}):
            with self.assertRaises(ValueError):
                self.plan([request])
        with self.assertRaises(ValueError):
            self.plan([{}] * 10001)


    def test_artifact_batch_indexes_tree_once(self):
        class CountedPaths(list):
            scans = 0
            def __iter__(self):
                self.scans += 1
                return super().__iter__()

        paths = CountedPaths(["shift.h", "b/shift.h", "a/shift.h", "a/other", "other"])
        selectors = ["shift.h", "a/shift.h", "b/shift.h", "other", "a/other", "missing"]
        requests = [{"isa": "any", "kind": "artifact", "value": q} for q in selectors]
        plan = build_queue(requests, {}, paths, REGISTRY, {}, "head")
        self.assertEqual(paths.scans, 1)
        self.assertEqual(plan["task_count"], 6)
        self.assertEqual(plan["requests"], len(selectors))
        self.assertEqual(plan, build_queue(list(reversed(requests)), {}, paths, REGISTRY, {}, "head"))
        tasks = {t["target"]: t for t in plan["tasks"]}
        self.assertEqual(tasks["a/shift.h"]["selectors"], ["a/shift.h", "shift.h"])
        self.assertEqual(tasks["shift.h"]["selectors"], ["shift.h"])
        self.assertEqual(tasks["missing"]["status"], "unknown")
        self.assertTrue(all(not t["runtime_admitted"] for t in plan["tasks"]))
        index = artifact_query_index(paths)
        for q in selectors:
            self.assertEqual(lookup_indexed_artifact(q, index), lookup_artifact(q, paths))
        for q in ("", "../shift.h", "a//shift.h", "/shift.h", "a/.."):
            with self.assertRaises(ValueError):
                lookup_indexed_artifact(q, index)
        paths.scans = 0
        build_queue([{"isa": "rv64", "kind": "helper", "value": "unknown"}],
                    {}, paths, REGISTRY, {}, "head")
        self.assertEqual(paths.scans, 0)

    def test_nul_artifact_refusal_in_direct_and_indexed_paths(self):
        paths = ["shift.h", "a/shift.h", "a/other"]
        index = artifact_query_index(paths)
        for q in ("\x00", "shift.h\x00", "a/\x00shift.h", "missing\x00"):
            with self.subTest(query=q):
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    lookup_artifact(q, paths)
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    lookup_indexed_artifact(q, index)
                with self.assertRaisesRegex(ValueError, "invalid artifact query"):
                    build_queue([{"isa": "any", "kind": "artifact", "value": q}],
                                {}, paths, REGISTRY, {}, "head")
        for q in ("shift.h", "a/shift.h", "missing"):
            self.assertEqual(lookup_indexed_artifact(q, index), lookup_artifact(q, paths))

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
    def test_pinned_malformed_manifest_is_refused_before_coverage(self):
        from unittest.mock import patch
        registry = {"schema": 1, "source_commit": "source", "source_tree": "tree",
                    "bundle_sha256": "bundle", "source_license": "license", "coverage_sha256": "coverage"}
        valid = dict(registry, kind="immutable_factory_archive_not_runtime")
        malformed = [(v, "manifest document type") for v in (None, [], True, 1, 1.0, "manifest")]
        for key in ("source_commit", "source_tree", "bundle_sha256", "source_license", "kind"):
            diagnostic = "archive boundary" if key == "kind" else "archive " + key
            missing = dict(valid)
            del missing[key]
            malformed.append((missing, diagnostic))
            for bad in (None, True, 1, 1.0, "", [], {}, "different"):
                malformed.append((dict(valid, **{key: bad}), diagnostic))
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp)
            for receipt, diagnostic in malformed:
                with self.subTest(receipt=receipt):
                    raw = json.dumps(receipt).encode("utf-8")
                    (archive / "manifest.json").write_bytes(raw)
                    pinned = dict(registry, manifest_sha256=hashlib.sha256(raw).hexdigest())
                    with patch("tools.factory_intake.read_pinned", wraps=read_pinned) as read, \
                         patch("tools.factory_intake.snapshot_bundle") as snapshot:
                        with self.assertRaisesRegex(ValueError, diagnostic):
                            audit(archive, archive, pinned)
                        read.assert_called_once_with(archive / "manifest.json", pinned["manifest_sha256"])
                        snapshot.assert_not_called()
            raw = json.dumps(valid).encode("utf-8")
            (archive / "manifest.json").write_bytes(raw)
            pinned = dict(registry, manifest_sha256=hashlib.sha256(raw).hexdigest())
            with self.assertRaises(FileNotFoundError) as caught:
                audit(archive, archive, pinned)
            self.assertEqual(Path(caught.exception.filename).name, "coverage.json")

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


class ManifestCounts(unittest.TestCase):
    def test_exact_integer_counts(self):
        coverage = {"qualified_names": 1, "catalog_helpers": 2, "remaining_count": 1}
        manifest = {"coverage": {"qualified": 1, "catalog": 2, "remaining": 1},
                    "source_history_commits": 1}
        validate_manifest_counts(manifest, coverage)
        for key, expected in manifest["coverage"].items():
            for bad in (float(expected), True, str(expected), None, -1, expected + 1):
                with self.subTest(key=key, bad=bad):
                    changed = copy.deepcopy(manifest)
                    changed["coverage"][key] = bad
                    with self.assertRaises(ValueError):
                        validate_manifest_counts(changed, coverage)
        for bad in (1.0, True, "1", None, -1, 0):
            changed = copy.deepcopy(manifest)
            changed["source_history_commits"] = bad
            with self.assertRaises(ValueError):
                validate_manifest_counts(changed, coverage)
        for bad in (None, [], 1):
            changed = copy.deepcopy(manifest)
            changed["coverage"] = bad
            with self.assertRaises(ValueError):
                validate_manifest_counts(changed, coverage)


class GitIsolation(unittest.TestCase):
    def test_disposable_bundle_intake_ignores_ambient_git_environment(self):
        import os
        from unittest.mock import patch
        from tools.factory_intake import git, sha
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "source"
            src.mkdir()
            git(src, "init", "--template=", "-q")
            (src / "helper.c").write_text("synthetic\n", encoding="utf-8")
            git(src, "add", "helper.c")
            git(src, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                "commit", "-qm", "fixture")
            commit = git(src, "rev-parse", "HEAD")
            tree = git(src, "rev-parse", "HEAD^{tree}")
            bundle = root / "factory-r112.bundle"
            git(src, "bundle", "create", str(bundle), "HEAD")
            coverage = {"schema": 1,
                        "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
                        "catalog_helpers": 1, "qualified_names": 0, "remaining_count": 1,
                        "qualified": {}, "remaining": ["helper"], "evidence": []}
            coverage_file = root / "coverage.json"
            coverage_file.write_text(json.dumps(coverage), encoding="utf-8")
            registry = {"schema": 1, "source_commit": commit, "source_tree": tree,
                        "source_license": "GPL-3.0-or-later", "bundle_sha256": sha(bundle),
                        "coverage_sha256": sha(coverage_file), "archive_commit": "fixture",
                        "families": []}
            receipt = {**registry, "kind": "immutable_factory_archive_not_runtime",
                       "source_history_commits": 1,
                       "coverage": {"qualified": 0, "catalog": 1, "remaining": 1}}
            (root / "manifest.json").write_text(json.dumps(receipt), encoding="utf-8")
            registry["manifest_sha256"] = sha(root / "manifest.json")
            before = sha(src / ".git" / "config")
            expected = audit(root, root, registry, artifact="helper.c")
            self.assertEqual(expected["artifact_matches"], [
                {"path": "helper.c", "status": "source_candidate_only", "runtime_admitted": False}])
            self.assertEqual(expected["admitted"], 0)
            poison = {"GIT_DIR": str(src / ".git"), "GIT_WORK_TREE": str(src),
                      "GIT_OBJECT_DIRECTORY": str(root / "missing-objects"),
                      "GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "init.defaultObjectFormat",
                      "GIT_CONFIG_VALUE_0": "invalid",
                      "GIT_TEMPLATE_DIR": str(root / "missing-template")}
            for env in [{k: v} for k, v in poison.items() if not k.startswith("GIT_CONFIG_")] + [poison]:
                with self.subTest(env=env), patch.dict(os.environ, env):
                    self.assertEqual(audit(root, root, registry, artifact="helper.c"), expected)
            self.assertEqual(sha(src / ".git" / "config"), before)
            self.assertEqual(git(src, "rev-parse", "HEAD"), commit)
            self.assertFalse((root / "missing-objects").exists())


class StrictEvidenceJSON(unittest.TestCase):
    def test_all_readers_reject_ambiguous_or_nonfinite_json(self):
        from tools.factory_intake import read
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "input.json"
            for raw in ('[{"x":1,"x":2}]', '[{"x":1,"\\u0078":2}]',
                        '[{"n":NaN}]', '[{"n":Infinity}]', '[{"n":-Infinity}]',
                        '[{"n":1e999}]', '[{"n":-1e999}]',
                        '[{"nested":{"a":1,"a":2}}]'):
                path.write_text(raw, encoding="utf-8")
                digest = hashlib.sha256(path.read_bytes()).hexdigest()
                for reader in (read, read_batch, lambda p: read_pinned(p, digest)):
                    with self.subTest(raw=raw, reader=reader):
                        with self.assertRaises(ValueError):
                            reader(path)
            raw = '[{"n":1.25,"s":"NaN","m":-2e3}]'
            path.write_text(raw, encoding="utf-8")
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            for reader in (read, read_batch, lambda p: read_pinned(p, digest)):
                self.assertEqual(reader(path), json.loads(raw))
            with self.assertRaisesRegex(ValueError, "hash"):
                read_pinned(path, "0" * 64)


class ShiftCounts(unittest.TestCase):
    def test_exact_positive_counts(self):
        for n in (1, 1344):
            validate_shift_counts({"model_proven": n}, n)

    def test_non_integer_and_wrong_counts(self):
        for counts, templates in (({"model_proven": 1344.0}, 1344),
                                  ({"model_proven": True}, 1),
                                  ({"model_proven": 1344}, 1344.0),
                                  ({"model_proven": 1}, True),
                                  ({"model_proven": 0}, 0),
                                  ({"model_proven": -1}, -1),
                                  ({"model_proven": 1343}, 1344),
                                  ({"model_proven": 1344, "blocked": 0}, 1344),
                                  ({}, 1344), (None, 1344), ([1344], 1344)):
            with self.subTest(counts=counts, templates=templates):
                with self.assertRaises(ValueError):
                    validate_shift_counts(counts, templates)


class BatchBudget(unittest.TestCase):
    def test_parser_limit(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "batch.json"
            item = {"isa": "rv64", "kind": "helper", "value": "csrr"}
            for count in (0, 9999, 10000, 10001):
                with self.subTest(count=count):
                    requests = [item] * count
                    path.write_text(json.dumps(requests), encoding="utf-8")
                    if count <= 10000:
                        self.assertEqual(read_batch(path), requests)
                    else:
                        with self.assertRaisesRegex(ValueError, "batch size"):
                            read_batch(path)

    def test_audit_rejects_over_budget_before_archive_access(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as tmp:
            absent = Path(tmp) / "absent"
            with patch("tools.factory_intake.git") as git_call:
                with self.assertRaisesRegex(ValueError, "batch size"):
                    audit(absent, absent, {"schema": 1}, batch=[{}] * 10001)
                with self.assertRaisesRegex(ValueError, "batch requests"):
                    audit(absent, absent, {"schema": 1}, batch={})
                git_call.assert_not_called()

    def test_all_helpers_budget_before_bundle_copy(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            def save(name, data):
                raw = json.dumps(data).encode()
                (root / name).write_bytes(raw)
                return hashlib.sha256(raw).hexdigest()
            bundle = b"synthetic bundle, never opened by git"
            (root / "factory-r112.bundle").write_bytes(bundle)
            registry = {"schema": 1, "source_commit": "c", "source_tree": "t",
                        "source_license": "test", "bundle_sha256": hashlib.sha256(bundle).hexdigest()}
            registry["manifest_sha256"] = save("manifest.json", {**registry,
                "kind": "immutable_factory_archive_not_runtime", "coverage": {"qualified": 0, "catalog": 2, "remaining": 2}, "source_history_commits": 1})
            registry["coverage_sha256"] = save("coverage.json", {"schema": 1,
                "scope": "bounded_helper_evidence_not_guest_isa_or_runtime_coverage",
                "catalog_helpers": 2, "qualified_names": 0, "remaining_count": 2,
                "qualified": {}, "remaining": ["a", "b"], "evidence": []})
            request = {"isa": "rv64", "kind": "helper", "value": "a"}
            with patch("tools.factory_intake.git", return_value="runtime"), patch("tools.factory_intake.snapshot_bundle", side_effect=RuntimeError("bundle reached")) as copy_bundle:
                with self.assertRaisesRegex(ValueError, "batch size"):
                    audit(root, root, registry, batch=[request] * 9999, all_helpers=True)
                copy_bundle.assert_not_called()
                with self.assertRaisesRegex(RuntimeError, "bundle reached"):
                    audit(root, root, registry, batch=[request] * 9998, all_helpers=True)
                copy_bundle.assert_called_once()


class BatchPreflight(unittest.TestCase):
    def test_malformed_selectors_refuse_before_git_or_archive(self):
        from unittest.mock import patch
        from tools.factory_intake import validate_requests
        bad = [
            None, {},
            {"isa": "rv64", "kind": "helper", "value": "x", "admit": True},
            {"isa": "rv64", "kind": "helper", "value": False},
            {"isa": "rv64", "kind": "helper", "value": ""},
            {"isa": "rv64", "kind": "helper", "value": "x" * 4097},
            {"isa": "rv64", "kind": "opcode", "value": "90"},
            {"isa": "amd64", "kind": "opcode", "value": "zz"},
            {"isa": "amd64", "kind": "opcode", "value": "  "},
            {"isa": "amd64", "kind": "opcode", "value": "90" * 16},
            {"isa": "any", "kind": "artifact", "value": "../x"},
            {"isa": "any", "kind": "artifact", "value": "a//x"},
            {"isa": "any", "kind": "artifact", "value": "a\x00x"},
        ]
        with tempfile.TemporaryDirectory() as tmp:
            absent = Path(tmp) / "absent"
            with patch("tools.factory_intake.git") as git_call, patch("tools.factory_intake.read_pinned") as read_call:
                for item in bad:
                    with self.subTest(item=item):
                        with self.assertRaises(ValueError):
                            audit(absent, absent, {"schema": 1}, batch=[item])
                        with self.assertRaises(ValueError):
                            validate_requests([item])
                git_call.assert_not_called()
                read_call.assert_not_called()
        for items in (
            [],
            [{"isa": "rv64", "kind": "helper", "value": "fadd_d"}],
            [{"isa": "amd64", "kind": "opcode", "value": "66 C1 EB 04"}],
            [{"isa": "amd64", "kind": "opcode", "value": "90" * 15}],
            [{"isa": "any", "kind": "artifact", "value": "source/x.h"}],
        ):
            validate_requests(items)


class RegistrySchemaTypes(unittest.TestCase):
    def test_schema_must_be_exact_integer_before_evidence_read(self):
        import tools.factory_intake as module
        from unittest.mock import patch
        invalid = [None, [], 1, {}, *[
            {"schema": v, "manifest_sha256": "pin"}
            for v in (True, 1.0, False, 0, -1, 2, "1", None, [], {})
        ]]
        for registry in invalid:
            with self.subTest(registry=registry), patch.object(module, "read_pinned") as read:
                with self.assertRaisesRegex(ValueError, "unknown registry schema"):
                    audit(Path("."), Path("archive"), registry)
                read.assert_not_called()
        with patch.object(module, "read_pinned", side_effect=ValueError("evidence sentinel")) as read:
            with self.assertRaisesRegex(ValueError, "evidence sentinel"):
                audit(Path("."), Path("archive"), {"schema": 1, "manifest_sha256": "pin"})
            read.assert_called_once_with(Path("archive/manifest.json"), "pin")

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
