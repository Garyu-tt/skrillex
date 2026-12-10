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

    def test_profile_exclusions_at_each_level_and_sibling_isolation(self):
        import itertools
        from copy import deepcopy

        excluded = {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_SVE"}]}
        unknown = {"_type": "AST.Function", "name": "IsFeatureImplemented",
                   "arguments": [{"_type": "AST.Identifier", "value": "FEAT_AES"}]}
        alternatives = [(None, False), (unknown, False), (excluded, True)]
        profile = {"capability_policy": {"excluded": ["SVE"]}}
        for (rc, rf), (gc, gf), (lc, lf) in itertools.product(alternatives, repeat=3):
            with self.subTest(root=rc, group=gc, leaf=lc):
                doc = fixture()
                root = doc["instructions"][0]
                group = root["children"][0]
                leaf = group["children"][0]
                root["condition"], group["condition"], leaf["condition"] = rc, gc, lc
                sibling = deepcopy(group)
                sibling["name"] = "sibling"
                sibling["condition"] = None
                sibling["children"][0]["condition"] = None
                root["children"].append(sibling)
                before = {tuple(row["path"]): row for row in inventory(doc, {})["forms"]}
                after = {tuple(row["path"]): row for row in inventory(doc, profile)["forms"]}
                self.assertEqual(set(before), set(after))
                for path, ruled_out in [(('A64', 'integer', 'ADD'), rf or gf or lf),
                                        (('A64', 'sibling', 'ADD'), rf)]:
                    self.assertEqual(after[path]["target_state"],
                                     "excluded" if ruled_out else "unclassified")
                    self.assertEqual(after[path]["id"], before[path]["id"])
                    self.assertEqual(after[path]["conditions"], before[path]["conditions"])
