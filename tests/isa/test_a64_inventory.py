# SPDX-License-Identifier: GPL-3.0-or-later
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
