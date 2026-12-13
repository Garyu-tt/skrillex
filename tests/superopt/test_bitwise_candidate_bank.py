# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent invariants for the bounded bitwise candidate bank."""
from functools import lru_cache
import unittest

from tools.superopt.bitwise import (
    candidate_graphs, direct_instruction_count, parse_graph, truth_table,
)


class CandidateBankTests(unittest.TestCase):
    def test_every_candidate_is_valid_shared_and_semantically_consistent(self):
        # Non-alphabetical names catch input-position/lexical-order confusion.
        for count in range(4):
            inputs = ("z", "a", "m")[:count]
            candidates = candidate_graphs(inputs)
            self.assertEqual(candidates, candidate_graphs(inputs))
            self.assertEqual(len(candidates), len(set(candidates)))
            self.assertLessEqual(len(candidates), count + 2 + 18 * (1 << (1 << count)))
            observed = set()
            for index, graph in enumerate(candidates):
                with self.subTest(inputs=inputs, candidate=index):
                    self.assertEqual(graph.inputs, inputs)
                    self.assertEqual(parse_graph(graph.as_json()), graph)
                    self.assertEqual(len(set(graph.nodes)), len(graph.nodes))
                    reachable = set()

                    def visit(node_index):
                        if node_index in reachable:
                            return
                        reachable.add(node_index)
                        op, *args = graph.nodes[node_index]
                        if op not in ("INPUT", "CONST"):
                            for child in args:
                                visit(child)

                    visit(graph.output)
                    self.assertEqual(reachable, set(range(len(graph.nodes))))
                    cost = sum(graph.nodes[i][0] not in ("INPUT", "CONST")
                               for i in reachable)
                    self.assertLessEqual(cost, 3)
                    self.assertEqual(direct_instruction_count(graph), cost)

                    expected = 0
                    for row in range(1 << count):
                        @lru_cache(None)
                        def evaluate(i):
                            op, *args = graph.nodes[i]
                            if op == "INPUT":
                                return bool(row & (1 << inputs.index(args[0])))
                            if op == "CONST":
                                return args[0] == "ones"
                            lhs, rhs = map(evaluate, args)
                            if op == "IAND":
                                return lhs and rhs
                            if op == "IOR":
                                return lhs or rhs
                            self.assertEqual(op, "IXOR")
                            return lhs != rhs

                        expected |= int(evaluate(graph.output)) << row
                        evaluate.cache_clear()
                    self.assertEqual(truth_table(graph), expected)
                    observed.add(expected)
            # The bounded bank can express every Boolean function on up to
            # two inputs; on three inputs it intentionally is not exhaustive.
            if count <= 2:
                self.assertEqual(observed, set(range(1 << (1 << count))))
            else:
                self.assertTrue({0x00, 0xff, 0x96, 0x69, 0xaa, 0xcc, 0xf0} <= observed)


if __name__ == "__main__":
    unittest.main()
