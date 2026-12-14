# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from tools.isa.import_a64 import inventory


class InheritedPredicateTests(unittest.TestCase):
    def test_exclusion_does_not_mask_malformed_inherited_condition(self):
        excluded = {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_SVE"}]}
        profile = {"capability_policy": {"excluded": ["SVE"]}}

        def document(first, second):
            return {"_type": "Instruction.Instructions", "instructions": [
                {"_type": "Instruction.InstructionSet", "name": "A64", "read_width": 32,
                 "condition": first, "children": [
                    {"_type": "Instruction.InstructionGroup", "name": "group",
                     "condition": second, "children": [
                        {"_type": "Instruction.Instruction", "name": "ADD"}]}]}]}

        for malformed in (False, [], {"_type": "AST.BinaryOp", "op": "&&"},
                          {"_type": "AST.Function", "name": "IsFeatureImplemented", "arguments": None}):
            for first, second in ((excluded, malformed), (malformed, excluded)):
                with self.subTest(first=first, second=second):
                    with self.assertRaisesRegex(ValueError, "invalid AARCHMRS predicate"):
                        inventory(document(first, second), profile)
        unknown = {"_type": "AST.Unknown"}
        for first, second in ((excluded, unknown), (unknown, excluded)):
            with self.subTest(first=first, second=second):
                doc = document(first, second)
                row = inventory(doc, profile)["forms"][0]
                control = inventory(doc, {})["forms"][0]
                self.assertEqual(row["target_state"], "excluded")
                self.assertEqual(control["target_state"], "unclassified")
                self.assertEqual(row["id"], control["id"])
