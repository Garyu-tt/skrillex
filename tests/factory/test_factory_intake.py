# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import os
import tempfile
from unittest.mock import patch
import unittest
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, audit, git, sha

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


class GitIsolation(unittest.TestCase):
    def test_disposable_bundle_intake_ignores_ambient_git_environment(self):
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
