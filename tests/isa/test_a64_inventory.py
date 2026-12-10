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

    def test_oracle_metadata_covers_all_scalar_and_move_wide_forms(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from copy import deepcopy
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023,
                 0x52824681, 0x72a00021, 0x12a24681,
                 0xd2824681, 0xf2a00021, 0x92a24681)
        names = [name for name, _ in cases()]
        self.assertEqual(len(names), len(words))
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': 'synthetic-' + name,
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'} for name, word in zip(names, words)]
        with redirect_stdout(StringIO()):
            verify({'forms': rows}, code, code)
            for i, name in enumerate(names):
                for field, bad in (
                    ('target_state', 'unknown'), ('target_state', None),
                    ('id', ''), ('id', rows[(i + 1) % len(rows)]['id']),
                    ('fixed_bits', {'mask': -1, 'value': words[i]}),
                    ('fixed_bits', {'mask': 0x1ffffffff, 'value': words[i]}),
                    ('path', name), ('path', [' ', name]),
                ):
                    with self.subTest(name=name, field=field, bad=bad):
                        changed = deepcopy(rows)
                        changed[i][field] = bad
                        with self.assertRaises(ValueError):
                            verify({'forms': changed}, code, code)
            verify({'forms': rows}, code, code)
