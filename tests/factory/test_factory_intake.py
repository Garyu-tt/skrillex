# SPDX-License-Identifier: GPL-2.0-or-later
import copy
import json
import tempfile
import unittest
from pathlib import Path
from tools.factory_intake import helper_index, lookup, lookup_helper, lookup_artifact, archive_member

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


class ArchiveMember(unittest.TestCase):
    def test_accepts_regular_nested_member(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "nested").mkdir()
            target = root / "nested" / "manifest.json"
            target.write_text("{}", encoding="utf-8")
            self.assertEqual(archive_member(root, "nested/manifest.json"), target.resolve())

    def test_rejects_windows_and_ambiguous_member_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in (r"C:\Windows\win.ini", r"\\server\share\manifest.json",
                         r"nested\..\manifest.json", "manifest.json\x00suffix"):
                with self.subTest(name=name), self.assertRaisesRegex(ValueError, "invalid archive member path"):
                    archive_member(root, name)

    def test_rejects_file_symlink(self):
        with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as outside:
            root = Path(tmp)
            external = Path(outside) / "manifest.json"
            external.write_text("{}", encoding="utf-8")
            link = root / "manifest.json"
            try:
                link.symlink_to(external)
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
            with self.assertRaisesRegex(ValueError, "symlink"):
                archive_member(root, "manifest.json")

    def test_rejects_symlinked_parent_directory(self):
        with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as outside:
            root = Path(tmp)
            external_dir = Path(outside)
            (external_dir / "manifest.json").write_text("{}", encoding="utf-8")
            link = root / "nested"
            try:
                link.symlink_to(external_dir, target_is_directory=True)
            except (OSError, NotImplementedError):
                self.skipTest("directory symlinks unavailable")
            with self.assertRaisesRegex(ValueError, "symlink"):
                archive_member(root, "nested/manifest.json")

    def test_rejects_internal_file_symlink(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            target = root / "real-manifest.json"
            target.write_text("{}", encoding="utf-8")
            link = root / "manifest.json"
            try:
                link.symlink_to(target)
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
            with self.assertRaisesRegex(ValueError, "symlink"):
                archive_member(root, "manifest.json")

    def test_rejects_dangling_symlink(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            link = root / "manifest.json"
            try:
                link.symlink_to(root / "missing.json")
            except (OSError, NotImplementedError):
                self.skipTest("symlinks unavailable")
            with self.assertRaisesRegex(ValueError, "symlink"):
                archive_member(root, "manifest.json")

    def test_rejects_windows_reserved_and_ambiguous_components(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("CON", "nul.txt", "nested/PRN.json", "name.", "name ",
                         "nested/file:stream", "COM1.log", "LPT9"):
                with self.subTest(name=name), self.assertRaisesRegex(
                    ValueError, "invalid archive member path"
                ):
                    archive_member(root, name)


if __name__ == "__main__":
    unittest.main()
