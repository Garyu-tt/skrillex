# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from tools.isa.import_a64 import inventory

def fixture():
    leaf={"_type":"Instruction.Instruction","name":"ADD","encoding":{"width":32,"values":[]},
          "operation_id":"add"}
    group={"_type":"Instruction.InstructionGroup","name":"integer","condition":{"feature":"example"},
           "encoding":{"width":32,"values":[]},"children":[leaf]}
    return {"_type":"Instruction.Instructions","instructions":[
        {"_type":"Instruction.InstructionSet","name":"A64","read_width":32,
         "encoding":{"width":32,"values":[]},"children":[group]}]}
class A64Tests(unittest.TestCase):
    def test_inheritance_and_determinism(self):
        data=fixture()
        first=inventory(data,{})
        self.assertEqual(first,inventory(data,{}))
        row=first["forms"][0]
        self.assertEqual(row["path"],["A64","integer","ADD"])
        self.assertEqual(len(row["encodings"]),3)
        self.assertEqual(row["conditions"],[{"feature":"example"}])
        self.assertEqual(row["target_state"],"unclassified")
    def test_bad_root(self):
        data=fixture()
        data["instructions"][0]["name"]="A32"
        with self.assertRaises(ValueError):
            inventory(data,{})
    def test_a64_root_must_be_instruction_set(self):
        for kind in ("Instruction.InstructionGroup", "Instruction.Instruction"):
            with self.subTest(kind=kind):
                data = fixture()
                data["instructions"][0]["_type"] = kind
                with self.assertRaisesRegex(ValueError, "32-bit A64 root"):
                    inventory(data, {})

    def test_duplicate(self):
        data=fixture()
        children=data["instructions"][0]["children"]
        children.append(children[0])
        with self.assertRaises(ValueError):
            inventory(data,{})

    def test_alias_instance_inheritance_and_sibling_isolation(self):
        data = fixture()
        group = data["instructions"][0]["children"][0]
        group["operation_id"] = "inherited"
        group["children"] = [
            {"_type": "Instruction.InstructionAlias", "name": "ALIAS",
             "condition": {"feature": "alias-only"}, "operation_id": "override",
             "assembly": {"template": "ALIAS"}},
            {"_type": "Instruction.InstructionInstance", "name": "INSTANCE",
             "assertions": ["example"]},
        ]
        report = inventory(data, {})
        self.assertEqual(report["entry_count"], 2)
        rows = {r["path"][-1]: r for r in report["forms"]}
        self.assertEqual(rows["ALIAS"]["operation"], "override")
        self.assertEqual(rows["INSTANCE"]["operation"], "inherited")
        self.assertEqual(rows["ALIAS"]["conditions"],
                         [{"feature": "example"}, {"feature": "alias-only"}])
        self.assertEqual(rows["INSTANCE"]["conditions"], [{"feature": "example"}])
        self.assertEqual(rows["ALIAS"]["assembly"], {"template": "ALIAS"})
        self.assertEqual(rows["INSTANCE"]["assertions"], ["example"])
        self.assertEqual(len(rows["INSTANCE"]["encodings"]), 2)
        group["children"].reverse()
        self.assertEqual(report["forms"], inventory(data, {})["forms"])

    def test_rejects_empty_unknown_and_ambiguous_roots(self):
        for case in ("empty", "unknown", "duplicate", "width"):
            with self.subTest(case=case):
                data = fixture()
                root = data["instructions"][0]
                if case == "empty":
                    root["children"] = []
                elif case == "unknown":
                    root["children"][0]["_type"] = "Instruction.Unrecognized"
                elif case == "duplicate":
                    data["instructions"].append(root)
                else:
                    root["read_width"] = 16
                with self.assertRaises(ValueError):
                    inventory(data, {})

    def test_cli_pinned_clean_checkout_and_repeatability(self):
        from tools.isa.import_a64 import canonical

        script = Path(__file__).resolve().parents[2] / "tools" / "isa" / "import_a64.py"
        with tempfile.TemporaryDirectory(prefix="a64-cli-") as directory:
            root = Path(directory)
            source = root / "source with spaces"
            source.mkdir()
            def git(*args):
                return subprocess.check_output(
                    ["git", "-C", str(source), *args], text=True,
                    stderr=subprocess.PIPE, timeout=10).strip()
            git("init", "-q")
            git("config", "user.name", "Inventory fixture")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            document = fixture()
            catalog = source / "Instructions.json"
            catalog.write_text(json.dumps(document), encoding="utf-8")
            git("add", "Instructions.json")
            git("commit", "-qm", "synthetic instruction catalog")
            revision = git("rev-parse", "HEAD")
            profile = {"source": {"revision": revision}, "name": "synthetic"}
            profile_path = root / "profile.json"
            profile_path.write_text(json.dumps(profile), encoding="utf-8")
            output = root / "nested output" / "inventory.json"

            def invoke():
                return subprocess.run(
                    [sys.executable, str(script), "--source-root", str(source),
                     "--profile", str(profile_path), "--output", str(output)],
                    cwd=root, capture_output=True, text=True, timeout=10)

            expected = canonical(inventory(document, profile)) + b"\n"
            for _ in range(2):
                result = invoke()
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(output.read_bytes(), expected)
            catalog.write_text(json.dumps(document, indent=2), encoding="utf-8")
            result = invoke()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("checkout is not clean", result.stderr)
            self.assertEqual(output.read_bytes(), expected)
            git("checkout", "--", "Instructions.json")
            profile["source"]["revision"] = "0" * len(revision)
            profile_path.write_text(json.dumps(profile), encoding="utf-8")
            result = invoke()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("revision mismatch", result.stderr)
            self.assertEqual(output.read_bytes(), expected)

    def test_identity_changes_only_with_identity_fields(self):
        from copy import deepcopy
        original = fixture()
        baseline = inventory(original, {})
        row = baseline["forms"][0]
        def changed(mutator):
            data = deepcopy(original)
            leaf = data["instructions"][0]["children"][0]["children"][0]
            mutator(leaf)
            return inventory(data, {})
        for field, value in (("assembly", {"template": "ADD"}),
                             ("assertions", ["synthetic"]),
                             ("description", "updated metadata")):
            with self.subTest(field=field):
                report = changed(lambda leaf: leaf.update({field: value}))
                self.assertEqual(report["forms"][0]["id"], row["id"])
                self.assertNotEqual(report["source_sha256"], baseline["source_sha256"])
        for field, value in (("name", "ADD2"), ("operation_id", "other"),
                             ("condition", {"feature": "other"}),
                             ("encoding", {"width": 32, "values": [{"value": 1}]})):
            with self.subTest(field=field):
                report = changed(lambda leaf: leaf.update({field: value}))
                self.assertNotEqual(report["forms"][0]["id"], row["id"])
                self.assertEqual(report["forms"][0]["target_state"], "unclassified")

    def test_equal_leaf_names_under_distinct_paths_are_distinct(self):
        from copy import deepcopy
        data = fixture()
        root = data["instructions"][0]
        other = deepcopy(root["children"][0])
        other["name"] = "other group"
        root["children"].append(other)
        report = inventory(data, {})
        self.assertEqual(report["entry_count"], 2)
        rows = report["forms"]
        self.assertEqual({r["path"][-1] for r in rows}, {"ADD"})
        self.assertEqual({r["path"][-2] for r in rows}, {"integer", "other group"})
        self.assertEqual(len({r["id"] for r in rows}), 2)
        self.assertEqual([r["id"] for r in rows], sorted(r["id"] for r in rows))
        root["children"].reverse()
        reordered = inventory(data, {})
        self.assertEqual(reordered["forms"], rows)
        self.assertNotEqual(reordered["source_sha256"], report["source_sha256"])

    def test_nested_instruction_and_instance_inherit_ordered_constraints(self):
        data = fixture()
        root = data["instructions"][0]
        root["condition"] = {"feature": "root"}
        group = root["children"][0]
        leaf = group["children"][0]
        leaf["condition"] = {"feature": "instruction"}
        leaf["children"] = [
            {"_type": "Instruction.InstructionInstance", "name": "INSTANCE",
             "condition": {"feature": "instance"},
             "encoding": {"width": 32, "values": [{"value": 3}]}},
            {"_type": "Instruction.InstructionAlias", "name": "ALIAS",
             "condition": None, "encoding": None, "operation_id": None},
        ]
        report = inventory(data, {})
        self.assertEqual(report["entry_count"], 3)
        rows = {row["path"][-1]: row for row in report["forms"]}
        inherited = [{"feature": "root"}, {"feature": "example"},
                     {"feature": "instruction"}]
        self.assertEqual(rows["ADD"]["conditions"], inherited)
        self.assertEqual(rows["ALIAS"]["conditions"], inherited)
        self.assertEqual(rows["INSTANCE"]["conditions"],
                         inherited + [{"feature": "instance"}])
        self.assertEqual(rows["ALIAS"]["encodings"], rows["ADD"]["encodings"])
        self.assertEqual(rows["INSTANCE"]["encodings"], rows["ADD"]["encodings"] +
                         [{"width": 32, "values": [{"value": 3}]}])
        self.assertEqual({row["operation"] for row in rows.values()}, {"add"})
        self.assertEqual({row["target_state"] for row in rows.values()}, {"unclassified"})

    def test_non_a64_root_does_not_enter_inventory(self):
        data = fixture()
        baseline = inventory(data, {})
        data["instructions"].insert(0, {
            "_type": "Instruction.InstructionSet", "name": "A32",
            "read_width": 32, "children": [
                {"_type": "Instruction.Instruction", "name": "UNRELATED"}]})
        report = inventory(data, {})
        self.assertEqual(report["forms"], baseline["forms"])
        self.assertEqual(report["entry_count"], baseline["entry_count"])
        self.assertNotEqual(report["source_sha256"], baseline["source_sha256"])

    @unittest.skipUnless(sys.platform.startswith("linux"), "requires POSIX C locale")
    def test_cli_reads_utf8_independently_of_locale(self):
        import os
        from tools.isa.import_a64 import canonical
        script = Path(__file__).resolve().parents[2] / "tools" / "isa" / "import_a64.py"
        with tempfile.TemporaryDirectory(prefix="a64-utf8-") as directory:
            root = Path(directory)
            source = root / "source"
            source.mkdir()
            def git(*args):
                return subprocess.check_output(
                    ["git", "-C", str(source), *args], text=True, timeout=10).strip()
            git("init", "-q")
            git("config", "user.name", "Inventory fixture")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            document = fixture()
            document["instructions"][0]["description"] = "Опис"
            (source / "Instructions.json").write_text(
                json.dumps(document, ensure_ascii=False), encoding="utf-8")
            git("add", "Instructions.json")
            git("commit", "-qm", "UTF-8 fixture")
            profile = {"source": {"revision": git("rev-parse", "HEAD")}, "name": "Каталог"}
            profile_path = root / "profile.json"
            profile_path.write_text(json.dumps(profile, ensure_ascii=False), encoding="utf-8")
            output = root / "inventory.json"
            env = {**os.environ, "LC_ALL": "C", "PYTHONUTF8": "0", "PYTHONCOERCECLOCALE": "0"}
            result = subprocess.run(
                [sys.executable, str(script), "--source-root", str(source),
                 "--profile", str(profile_path), "--output", str(output)],
                env=env, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(output.read_bytes(), canonical(inventory(document, profile)) + b"\n")

    def test_cli_invalid_pinned_catalog_preserves_output(self):
        script = Path(__file__).resolve().parents[2] / "tools" / "isa" / "import_a64.py"
        with tempfile.TemporaryDirectory(prefix="a64-invalid-") as directory:
            root = Path(directory)
            source = root / "source"
            source.mkdir()

            def git(*args):
                return subprocess.check_output(
                    ["git", "-C", str(source), *args], text=True, timeout=10).strip()

            git("init", "-q")
            git("config", "user.name", "Inventory fixture")
            git("config", "user.email", "fixture@example.invalid")
            git("config", "commit.gpgsign", "false")
            profile = root / "profile.json"
            output = root / "inventory.json"
            previous = b"previous inventory\n"
            output.write_bytes(previous)
            invalid = fixture()
            invalid["instructions"][0]["children"] = []
            for payload in ("{", json.dumps(invalid)):
                with self.subTest(payload=payload):
                    (source / "Instructions.json").write_text(payload, encoding="utf-8")
                    git("add", "Instructions.json")
                    git("commit", "-qm", "invalid fixture")
                    profile.write_text(json.dumps({"source": {"revision": git("rev-parse", "HEAD")}}),
                                       encoding="utf-8")
                    self.assertEqual(git("status", "--porcelain"), "")
                    for target in (output, root / "not-created" / "inventory.json"):
                        result = subprocess.run(
                            [sys.executable, str(script), "--source-root", str(source),
                             "--profile", str(profile), "--output", str(target)],
                            capture_output=True, timeout=10)
                        self.assertNotEqual(result.returncode, 0, result.stderr)
                        self.assertEqual(output.read_bytes(), previous)
                        self.assertFalse((root / "not-created").exists())

    def test_canonical_key_order_and_profile_independence(self):
        from tools.isa.import_a64 import canonical

        def reverse_keys(value):
            if isinstance(value, dict):
                return {key: reverse_keys(value[key]) for key in reversed(value)}
            if isinstance(value, list):
                return [reverse_keys(item) for item in value]
            return value

        document = fixture()
        profile = {"name": "synthetic", "source": {"revision": "fixture"}}
        baseline = inventory(document, profile)
        reordered = inventory(reverse_keys(document), reverse_keys(profile))
        self.assertEqual(canonical(baseline), canonical(reordered))
        other = inventory(document, {"name": "other target"})
        self.assertEqual(other["forms"], baseline["forms"])
        self.assertEqual(other["source_sha256"], baseline["source_sha256"])
        self.assertNotEqual(canonical(other), canonical(baseline))
        self.assertTrue(all(row["target_state"] == "unclassified" for row in other["forms"]))


    def test_inventory_identity_digest_and_metadata_contract(self):
        import hashlib
        from copy import deepcopy

        document = fixture()
        leaf = document["instructions"][0]["children"][0]["children"][0]
        leaf["description"] = "Synthetic instruction"
        leaf["assembly"] = {"template": "ADD"}
        leaf["assertions"] = ["example"]
        profile = {"name": "fixture", "source": {"revision": "test"}}
        before = deepcopy((document, profile))
        report = inventory(document, profile)
        row = report["forms"][0]
        identity = {
            "path": ["A64", "integer", "ADD"],
            "kind": "Instruction.Instruction",
            "encodings": [{"width": 32, "values": []}] * 3,
            "conditions": [{"feature": "example"}],
            "operation": "add",
        }

        def digest(value):
            encoded = json.dumps(value, sort_keys=True, separators=(",", ":"),
                                 ensure_ascii=False).encode("utf-8")
            return hashlib.sha256(encoded).hexdigest()

        self.assertEqual(row["id"], "a64:" + digest(identity)[:24])
        self.assertEqual(report["source_sha256"], digest(document))
        self.assertEqual({key: row[key] for key in identity}, identity)
        self.assertEqual(row["metadata"], {
            "_type": "Instruction.Instruction", "name": "ADD",
            "operation_id": "add", "description": "Synthetic instruction",
        })
        self.assertEqual(row["assembly"], {"template": "ADD"})
        self.assertEqual(row["assertions"], ["example"])
        self.assertEqual(row["target_state"], "unclassified")
        self.assertEqual((document, profile), before)
