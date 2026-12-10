# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from tools.isa.import_a64 import inventory


class BooleanLiteralTests(unittest.TestCase):
    def test_boolean_literal_requires_actual_json_boolean(self):
        profile = {"capability_policy": {"excluded": ["SVE"]}}
        excluded = {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_SVE"}]}

        def document(condition):
            return {"_type": "Instruction.Instructions", "instructions": [
                {"_type": "Instruction.InstructionSet", "name": "A64", "read_width": 32,
                 "condition": condition, "children": [
                    {"_type": "Instruction.Instruction", "name": "ADD"}]}]}

        def contexts(node):
            yield node
            for op in ("&&", "||"):
                for left, right in ((excluded, node), (node, excluded)):
                    yield {"_type": "AST.BinaryOp", "op": op, "left": left, "right": right}

        malformed = [{"_type": "AST.Bool"}] + [
            {"_type": "AST.Bool", "value": value}
            for value in (None, 0, 1, "false", "true", [], {})]
        for literal in malformed:
            for condition in contexts(literal):
                with self.subTest(condition=condition):
                    with self.assertRaisesRegex(ValueError, "invalid AARCHMRS predicate Boolean literal"):
                        inventory(document(condition), profile)
        for value in (False, True):
            for i, condition in enumerate(contexts({"_type": "AST.Bool", "value": value})):
                with self.subTest(condition=condition):
                    doc = document(condition)
                    row = inventory(doc, profile)["forms"][0]
                    control = inventory(doc, {})["forms"][0]
                    expected = "excluded" if not value or i in (1, 2) else "unclassified"
                    self.assertEqual(row["target_state"], expected)
                    self.assertEqual(row["id"], control["id"])
