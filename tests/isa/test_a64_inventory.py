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
    def test_profile_exclusions_respect_boolean_structure_and_identity(self):
        def feature(name):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_" + name}]}

        def binary(op, left, right):
            return {"_type": "AST.BinaryOp", "op": op, "left": left, "right": right}

        sve, sme, aes = map(feature, ("SVE", "SME", "AES"))
        cases = [(sve, "excluded"), (aes, "unclassified"),
                 (binary("&&", sve, aes), "excluded"),
                 (binary("||", sve, aes), "unclassified"),
                 (binary("||", sve, sme), "excluded"),
                 ({"_type": "AST.UnaryOp", "op": "!", "operand": sve}, "unclassified")]
        profile = {"capability_policy": {"excluded": ["SVE", "SME"]}}
        for condition, expected in cases:
            with self.subTest(condition=condition):
                doc = fixture()
                doc["instructions"][0]["children"][0]["condition"] = condition
                row = inventory(doc, profile)["forms"][0]
                self.assertEqual(row["target_state"], expected)
                self.assertEqual(row["id"], inventory(doc, {})["forms"][0]["id"])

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

    def test_nested_exclusions_do_not_leak_between_siblings(self):
        def feature(name):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_" + name}]}

        def binary(op, left, right):
            return {"_type": "AST.BinaryOp", "op": op, "left": left, "right": right}

        sve, sme, aes = map(feature, ("SVE", "SME", "AES"))
        profile = {"capability_policy": {"excluded": ["SVE", "SME"]}}
        cases = [(binary("||", binary("&&", sve, aes), sme), "excluded"),
                 (binary("&&", binary("||", sve, aes), sme), "excluded"),
                 (binary("||", binary("&&", sve, sme), aes), "unclassified"),
                 (binary("&&", binary("||", sve, aes), aes), "unclassified"),
                 ({"_type": "AST.Bool", "value": False}, "excluded"),
                 ({"_type": "AST.Bool", "value": True}, "unclassified")]
        for condition, expected in cases:
            with self.subTest(condition=condition):
                doc = fixture()
                root = doc["instructions"][0]
                root["condition"] = aes
                group = root["children"][0]
                group["condition"] = condition
                leaf = group["children"][0]
                leaf["children"] = [{"_type": "Instruction.InstructionAlias", "name": "alias"}]
                root["children"].append({"_type": "Instruction.Instruction", "name": "sibling"})
                baseline = inventory(doc, {})
                result = inventory(doc, profile)
                rows = {row["path"][-1]: row for row in result["forms"]}
                self.assertEqual(set(rows), {"ADD", "alias", "sibling"})
                for name in ("ADD", "alias"):
                    self.assertEqual(rows[name]["target_state"], expected)
                    self.assertEqual(rows[name]["conditions"], [aes, condition])
                self.assertEqual(rows["sibling"]["target_state"], "unclassified")
                self.assertEqual(rows["sibling"]["conditions"], [aes])
                self.assertEqual([r["id"] for r in baseline["forms"]], [r["id"] for r in result["forms"]])
