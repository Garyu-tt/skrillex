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

    def test_malformed_evaluated_predicates_have_explicit_schema_errors(self):
        def feature(args):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented", "arguments": args}

        sve = {"_type": "AST.Identifier", "value": "FEAT_SVE"}
        valid = feature([sve])
        cases = [False, 1, "FEAT_SVE", [],
                 feature(None), feature("FEAT_SVE"), feature({}), feature([None]),
                 feature(["FEAT_SVE"]), feature([{"_type": "AST.Identifier", "value": []}]),
                 {"_type": "AST.BinaryOp", "left": valid, "right": valid},
                 {"_type": "AST.BinaryOp", "op": None, "left": valid, "right": valid},
                 {"_type": "AST.BinaryOp", "op": "&&", "left": valid},
                 {"_type": "AST.BinaryOp", "op": "||", "left": None, "right": valid}]
        profile = {"capability_policy": {"excluded": ["SVE"]}}
        for condition in cases:
            with self.subTest(condition=condition):
                doc = fixture()
                doc["instructions"][0]["children"][0]["condition"] = condition
                with self.assertRaisesRegex(ValueError, "invalid AARCHMRS predicate"):
                    inventory(doc, profile)
        for condition, state in [(valid, "excluded"),
                                 (feature([{"_type": "AST.Other"}]), "unclassified"),
                                 (feature([]), "unclassified"),
                                 ({"_type": "AST.Bool", "value": False}, "excluded"),
                                 ({"_type": "AST.Bool", "value": True}, "unclassified"),
                                 ({"_type": "AST.Unknown"}, "unclassified"),
                                 ({"_type": "AST.BinaryOp", "op": "==", "left": valid,
                                   "right": valid}, "unclassified")]:
            with self.subTest(condition=condition):
                doc = fixture()
                doc["instructions"][0]["children"][0]["condition"] = condition
                self.assertEqual(inventory(doc, profile)["forms"][0]["target_state"], state)

    def test_inherited_exclusion_does_not_hide_malformed_predicates(self):
        excluded = {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_SVE"}]}
        profile = {"capability_policy": {"excluded": ["SVE"]}}
        for malformed in (False, [], {"_type": "AST.BinaryOp", "op": "&&", "left": excluded}):
            for first, second in ((0, 1), (0, 2), (1, 2)):
                for reverse in (False, True):
                    with self.subTest(malformed=malformed, first=first, second=second, reverse=reverse):
                        doc = fixture()
                        root = doc["instructions"][0]
                        group = root["children"][0]
                        nodes = [root, group, group["children"][0]]
                        values = (malformed, excluded) if reverse else (excluded, malformed)
                        nodes[first]["condition"], nodes[second]["condition"] = values
                        with self.assertRaisesRegex(ValueError, "invalid AARCHMRS predicate"):
                            inventory(doc, profile)
        for other in ({"_type": "AST.Unknown"}, {"_type": "AST.Bool", "value": True}):
            doc = fixture()
            root = doc["instructions"][0]
            root["condition"] = excluded
            root["children"][0]["condition"] = other
            row = inventory(doc, profile)["forms"][0]
            self.assertEqual(row["target_state"], "excluded")
            self.assertEqual(row["id"], inventory(doc, {})["forms"][0]["id"])
