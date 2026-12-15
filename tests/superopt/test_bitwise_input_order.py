# SPDX-License-Identifier: GPL-3.0-or-later
from itertools import permutations
import unittest

from tools.superopt.bitwise import candidate_graphs, direct_instruction_count, parse_graph, truth_table


class InputOrderTests(unittest.TestCase):
    def test_all_candidates_preserve_named_semantics_under_signature_permutations(self):
        # Evaluate all rows of every generated candidate against an independent
        # named-input Boolean oracle, not a second call to truth_table.
        for count in range(4):
            names = ("a", "b", "c")[:count]
            for candidate in candidate_graphs(names):
                raw = candidate.as_json()
                for order in permutations(names):
                    reordered = parse_graph({**raw, "inputs": list(order)})
                    expected = 0
                    for row in range(1 << count):
                        bits = {name: bool(row & (1 << i)) for i, name in enumerate(order)}
                        values = []
                        for op, operand, *rest in candidate.nodes:
                            if op == "INPUT":
                                value = bits[operand]
                            elif op == "CONST":
                                value = operand == "ones"
                            elif op == "IAND":
                                value = values[operand] and values[rest[0]]
                            elif op == "IOR":
                                value = values[operand] or values[rest[0]]
                            elif op == "IXOR":
                                value = values[operand] != values[rest[0]]
                            else:
                                self.fail(f"unexpected opcode {op}")
                            values.append(value)
                        expected |= int(values[candidate.output]) << row
                    self.assertEqual(truth_table(reordered), expected, (order, raw))
                    self.assertEqual(direct_instruction_count(reordered),
                                     direct_instruction_count(candidate))
