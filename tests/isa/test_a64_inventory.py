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

    def test_malformed_exclusion_policy_fails_closed(self):
        for policy in (None, [], "SVE", {"excluded": "SVE"},
                       {"excluded": {"SVE": True}}, {"excluded": None},
                       {"excluded": 1}, {"excluded": [1]}, {"excluded": [""]},
                       {"excluded": ["SVE "]}, {"excluded": ["FEAT_SVE"]},
                       {"excluded": ["SVE", None]}):
            with self.subTest(policy=policy):
                with self.assertRaisesRegex(ValueError, "capability_policy"):
                    inventory(fixture(), {"capability_policy": policy})
        for profile in (None, [], "SVE"):
            with self.subTest(profile=profile):
                with self.assertRaisesRegex(ValueError, "profile"):
                    inventory(fixture(), profile)
        doc = fixture()
        doc["instructions"][0]["children"][0]["condition"] = {
            "_type": "AST.Function", "name": "IsFeatureImplemented",
            "arguments": [{"_type": "AST.Identifier", "value": "FEAT_SVE"}]}
        for profile in ({}, {"capability_policy": {}}, {"capability_policy": {"excluded": []}},
                        {"capability_policy": {"excluded": ["SME"]}},
                        {"capability_policy": {"excluded": ["SVE"]}}):
            with self.subTest(profile=profile):
                row = inventory(doc, profile)["forms"][0]
                self.assertEqual(row["target_state"], "excluded" if profile.get(
                    "capability_policy", {}).get("excluded") == ["SVE"] else "unclassified")
                self.assertEqual(row["id"], inventory(doc, {})["forms"][0]["id"])
