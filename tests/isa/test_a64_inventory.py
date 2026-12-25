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
