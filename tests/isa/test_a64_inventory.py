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

    def test_profile_exclusions_across_levels_and_siblings(self):
        from itertools import product

        def feature(name):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_" + name}]}

        def binary(op, left, right):
            return {"_type": "AST.BinaryOp", "op": op, "left": left, "right": right}

        sve, sme, aes = map(feature, ("SVE", "SME", "AES"))
        cases = [(None, False), ({"_type": "AST.Bool", "value": False}, True),
                 (binary("||", sve, aes), False),
                 (binary("||", binary("&&", sve, aes), sme), True)]
        profile = {"capability_policy": {"excluded": ["SVE", "SME"]}}
        for kind, (rc, rf), (gc, gf), (lc, lf) in product(
                ("Instruction", "InstructionAlias", "InstructionInstance"), cases, cases, cases):
            with self.subTest(kind=kind, root=rc, group=gc, leaf=lc):
                doc = fixture()
                root = doc["instructions"][0]
                group = root["children"][0]
                leaf = group["children"][0]
                leaf["_type"] = "Instruction." + kind
                root["condition"], group["condition"], leaf["condition"] = rc, gc, lc
                root["children"].append({"_type": "Instruction.Instruction", "name": "SIBLING"})
                group["children"].append({"_type": "Instruction.Instruction", "name": "PEER"})
                baseline = {row["id"]: row for row in inventory(doc, {})["forms"]}
                result = inventory(doc, profile)
                self.assertEqual(result["entry_count"], 3)
                self.assertEqual(set(baseline), {row["id"] for row in result["forms"]})
                expected = {"ADD": rf or gf or lf, "PEER": rf or gf, "SIBLING": rf}
                for row in result["forms"]:
                    self.assertEqual(row["target_state"],
                                     "excluded" if expected[row["path"][-1]] else "unclassified")
                    self.assertEqual(row["conditions"], baseline[row["id"]]["conditions"])
                    self.assertEqual(row["encodings"], baseline[row["id"]]["encodings"])
