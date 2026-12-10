# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from tools.isa.import_a64 import fixed_bits, inventory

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

    def test_fixed_bits_use_lsb_ranges_and_skip_advisory_bits(self):
        def encoding(start, bits, advisory):
            return {"values": [{"range": {"start": start, "width": len(bits)},
                                "value": {"value": f"'{bits}'"},
                                "should_be_mask": {"value": f"'{advisory}'"}}]}

        parent = encoding(27, "1x01", "0001")
        child = encoding(30, "11", "00")
        self.assertEqual(fixed_bits([parent, child]),
                         {"mask": 0xd0000000, "value": 0xc0000000})
        for invalid in (encoding(30, "0", "0"), encoding(31, "11", "00"),
                        encoding(0, "1?", "00"), encoding(0, "11", "0")):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                fixed_bits([parent, invalid])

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
