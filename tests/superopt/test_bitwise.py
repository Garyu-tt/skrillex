# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
from copy import deepcopy
from io import StringIO
import json
from pathlib import Path
import tempfile
import unittest

from tools.superopt.bitwise import (
    GRAPH_FORMAT, MAX_JSON_BYTES, MAX_NODES, RewriteError, _features,
    candidate_graphs, direct_instruction_count, main, make_record, parse_graph,
    propose_rewrite, read_json, train_ranker, truth_table, verify_record, write_record,
)


def graph(inputs, *nodes, output=None):
    return {
        "format": GRAPH_FORMAT,
        "inputs": inputs,
        "nodes": [list(node) for node in nodes],
        "output": len(nodes) - 1 if output is None else output,
    }


DISTRIBUTED = graph(["x", "y", "z"], ("INPUT", "x"), ("INPUT", "y"),
                    ("INPUT", "z"), ("IAND", 0, 1), ("IAND", 0, 2), ("IOR", 3, 4))
FACTORED = graph(["x", "y", "z"], ("INPUT", "x"), ("INPUT", "y"),
                 ("INPUT", "z"), ("IOR", 1, 2), ("IAND", 0, 3))


class BitwiseTests(unittest.TestCase):
    def test_exact_truth_table_and_reachable_cost(self):
        source = parse_graph(DISTRIBUTED)
        target = parse_graph(FACTORED)
        self.assertEqual(truth_table(source), 0xA8)
        self.assertEqual(truth_table(target), 0xA8)
        shared = parse_graph(graph(
            ["x", "y"], ("INPUT", "x"), ("INPUT", "y"), ("IAND", 0, 1),
            ("IXOR", 2, 2), ("IOR", 0, 1), output=3))
        self.assertEqual(truth_table(shared), 0)
        self.assertEqual(direct_instruction_count(shared), 2)

    def test_candidate_bank_against_packed_truth_and_reachable_cost_oracles(self):
        import operator

        operations = {"IAND": operator.and_, "IOR": operator.or_, "IXOR": operator.xor}
        for count in range(4):
            inputs = ("z", "x", "y")[:count]
            rows = 1 << count
            mask = (1 << rows) - 1
            patterns = dict(zip(inputs, (0xAA & mask, 0xCC & mask, 0xF0 & mask)))
            candidates = candidate_graphs(inputs)
            self.assertTrue(candidates)
            for index, candidate in enumerate(candidates):
                with self.subTest(inputs=inputs, candidate=index):
                    self.assertEqual(candidate.inputs, inputs)
                    packed = []
                    for op, first, *rest in candidate.nodes:
                        if op == "INPUT":
                            value = patterns[first]
                        elif op == "CONST":
                            self.assertIn(first, ("ones", "zero"))
                            value = mask if first == "ones" else 0
                        else:
                            self.assertIn(op, operations)
                            self.assertTrue(0 <= first < len(packed))
                            self.assertTrue(0 <= rest[0] < len(packed))
                            value = operations[op](packed[first], packed[rest[0]])
                        packed.append(value)
                    self.assertEqual(truth_table(candidate), packed[candidate.output])
                    # Propagate reachability backwards once through the topological order.
                    reachable = {candidate.output}
                    cost = 0
                    for node_index in range(len(candidate.nodes) - 1, -1, -1):
                        op, *args = candidate.nodes[node_index]
                        if node_index in reachable and op in operations:
                            cost += 1
                            reachable.update(args)
                    self.assertEqual(direct_instruction_count(candidate), cost)

    def test_dead_nodes_at_graph_limit_cannot_forge_cost_savings(self):
        def padded(raw):
            result = deepcopy(raw)
            while len(result["nodes"]) < MAX_NODES:
                last = len(result["nodes"]) - 1
                result["nodes"].append(["IXOR", last, last])
            return result

        for raw, expected_cost in ((DISTRIBUTED, 3), (FACTORED, 2)):
            full = padded(raw)
            parsed = parse_graph(full)
            self.assertEqual(len(parsed.nodes), MAX_NODES)
            self.assertEqual(truth_table(parsed), 0xA8)
            self.assertEqual(direct_instruction_count(parsed), expected_cost)
            with self.assertRaisesRegex(RewriteError, "strictly reduce"):
                make_record(parsed, parse_graph(raw))
            for bad in (["IXOR", MAX_NODES - 1, 0], ["GET_FLAG", 0, 0]):
                malformed = deepcopy(full)
                malformed["nodes"][-1] = bad
                with self.assertRaises(RewriteError):
                    parse_graph(malformed)
        for before in (DISTRIBUTED, padded(DISTRIBUTED)):
            for after in (FACTORED, padded(FACTORED)):
                with self.subTest(before=len(before["nodes"]), after=len(after["nodes"])):
                    record = make_record(parse_graph(before), parse_graph(after))
                    self.assertEqual(record["proof"], {"truth_table": 0xA8, "rows": 8,
                                                       "before_instructions": 3, "after_instructions": 2})
                    self.assertEqual(verify_record(record), record)
                    forged = deepcopy(record)
                    forged["proof"]["before_instructions"] = len(padded(before)["nodes"]) - 3
                    with self.assertRaisesRegex(RewriteError, "stored proof"):
                        verify_record(forged)

    def test_model_training_is_deterministic(self):
        examples = candidate_graphs(("x", "y", "z"))
        self.assertLess(len(examples), 3 * 3 * 2 * 256 + 5)
        model = train_ranker(examples)
        self.assertEqual(train_ranker(examples), model)
        self.assertGreater(model.training_pairs, 0)
        self.assertTrue(any(model.weights))
        self.assertGreater(model.score(_features(parse_graph(FACTORED))),
                           model.score(_features(parse_graph(DISTRIBUTED))))

    def test_propose_and_roundtrip(self):
        before = parse_graph(DISTRIBUTED)
        record = propose_rewrite(before)
        self.assertIsNotNone(record)
        self.assertEqual(record, propose_rewrite(before))
        self.assertEqual(record["proof"], {
            "truth_table": 0xA8, "rows": 8, "before_instructions": 3,
            "after_instructions": 2,
        })
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "rewrite.json"
            write_record(path, record)
            initial = path.read_bytes()
            write_record(path, record)
            self.assertEqual(path.read_bytes(), initial)
            self.assertEqual(verify_record(read_json(path)), record)

    def test_wrong_rewrites_cannot_be_persisted_even_with_forged_proof(self):
        incorrect = graph(["x", "y", "z"], ("INPUT", "x"), ("INPUT", "y"),
                          ("IOR", 0, 1))
        before = parse_graph(DISTRIBUTED)
        with self.assertRaisesRegex(RewriteError, "truth-table row"):
            make_record(before, parse_graph(incorrect))
        valid = make_record(before, parse_graph(FACTORED))
        invalid = deepcopy(valid)
        invalid["after"] = incorrect
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "rewrite.json"
            write_record(path, valid)
            with self.assertRaises(RewriteError):
                write_record(path, invalid)
            self.assertEqual(verify_record(read_json(path)), valid)
        for field in ("before_instructions", "truth_table"):
            tampered = deepcopy(valid)
            tampered["proof"][field] ^= 1
            with self.subTest(field=field), self.assertRaises(RewriteError):
                verify_record(tampered)
        tampered = deepcopy(valid)
        tampered["after"]["inputs"] = ["y", "x", "z"]
        with self.assertRaisesRegex(RewriteError, "input signature"):
            verify_record(tampered)

    def test_proof_fields_require_exact_recomputed_integers(self):
        class HookInt(int):
            calls = 0
            def __eq__(self, other):
                type(self).calls += 1
                raise AssertionError("proof equality invoked")
            __ne__ = __eq__

        constant_before = graph([], ("CONST", "ones"), ("CONST", "zero"),
                                ("IXOR", 0, 1))
        constant_after = graph([], ("CONST", "ones"))
        for before, after in ((DISTRIBUTED, FACTORED), (constant_before, constant_after)):
            valid = make_record(parse_graph(before), parse_graph(after))
            with tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "rewrite.json"
                absent = Path(directory) / "absent.json"
                write_record(path, valid)
                original = path.read_bytes()
                for field, value in valid["proof"].items():
                    for bad in (float(value), HookInt(value), str(value), None,
                                value ^ 1, True, False, -1):
                        raw = deepcopy(valid)
                        raw["proof"][field] = bad
                        with self.subTest(field=field, value=bad):
                            with self.assertRaisesRegex(RewriteError, "stored proof"):
                                verify_record(raw)
                            with self.assertRaises(RewriteError):
                                write_record(path, raw)
                            with self.assertRaises(RewriteError):
                                write_record(absent, raw)
                            self.assertEqual(path.read_bytes(), original)
                            self.assertEqual(set(Path(directory).iterdir()), {path})
                self.assertEqual(verify_record(valid), valid)
                write_record(path, valid)
                self.assertEqual(path.read_bytes(), original)
        self.assertEqual(HookInt.calls, 0)

    def test_record_envelope_rejects_subclasses_before_hooks_or_writes(self):
        class HookText(str):
            calls = 0
            __hash__ = str.__hash__
            def __eq__(self, other):
                type(self).calls += 1
                raise AssertionError("record text equality invoked")
            __ne__ = __eq__

        class HookDict(dict):
            calls = 0
            def __iter__(self):
                type(self).calls += 1
                raise AssertionError("record dict iteration invoked")
            def __getitem__(self, key):
                type(self).calls += 1
                raise AssertionError("record dict lookup invoked")
            def values(self):
                type(self).calls += 1
                raise AssertionError("record dict values invoked")

        valid = make_record(parse_graph(DISTRIBUTED), parse_graph(FACTORED))
        def replace_key(raw, key):
            return {HookText(k) if k == key else k: v for k, v in raw.items()}

        malformed = [HookDict(valid), {**valid, "proof": HookDict(valid["proof"])},
                     {**valid, "format": HookText(valid["format"])},
                     {**valid, "target": HookText(valid["target"])}]
        malformed += [replace_key(valid, key) for key in valid]
        malformed += [{**valid, "proof": replace_key(valid["proof"], key)}
                      for key in valid["proof"]]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "rewrite.json"
            missing = Path(directory) / "missing.json"
            write_record(path, valid)
            original = path.read_bytes()
            for index, raw in enumerate(malformed):
                with self.subTest(index=index):
                    with self.assertRaises(RewriteError):
                        verify_record(raw)
                    with self.assertRaises(RewriteError):
                        write_record(path, raw)
                    with self.assertRaises(RewriteError):
                        write_record(missing, raw)
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(set(Path(directory).iterdir()), {path})
            self.assertEqual(verify_record(valid), valid)
        self.assertEqual(HookText.calls, 0)
        self.assertEqual(HookDict.calls, 0)

    def test_record_publication_failure_preserves_destination_and_cleans_temp(self):
        from unittest.mock import patch

        valid = make_record(parse_graph(DISTRIBUTED), parse_graph(FACTORED))
        def interrupted_dump(proof, output, **kwargs):
            output.write('{"partial":')
            raise OSError("injected serialization failure")

        def interrupted_replace(temp, destination):
            self.assertEqual(temp.parent, destination.parent)
            self.assertNotEqual(temp, destination)
            self.assertEqual(json.loads(temp.read_bytes()), valid)
            raise OSError("injected replacement failure")

        for phase in ("serialization", "replacement"):
            for existing in (False, True):
                with self.subTest(phase=phase, existing=existing):
                    with tempfile.TemporaryDirectory() as directory:
                        path = Path(directory) / "rewrite.json"
                        original = b"previous published content\n"
                        if existing:
                            path.write_bytes(original)
                        if phase == "serialization":
                            failure = patch.object(json, "dump", side_effect=interrupted_dump)
                        else:
                            failure = patch.object(Path, "replace", autospec=True,
                                                   side_effect=interrupted_replace)
                        with failure, self.assertRaisesRegex(OSError, f"injected {phase} failure"):
                            write_record(path, valid)
                        self.assertEqual(set(Path(directory).iterdir()), {path} if existing else set())
                        if existing:
                            self.assertEqual(path.read_bytes(), original)
                        else:
                            self.assertFalse(path.exists())
                        write_record(path, valid)
                        self.assertEqual(verify_record(read_json(path)), valid)
                        self.assertEqual(set(Path(directory).iterdir()), {path})

    def test_constants_and_non_improvement(self):
        const = parse_graph(graph([], ("CONST", "ones"), ("CONST", "zero"),
                                  ("IXOR", 0, 1)))
        self.assertEqual(truth_table(const), 1)
        record = propose_rewrite(const)
        self.assertEqual(record["after"]["nodes"], [["CONST", "ones"]])
        target = parse_graph(record["after"])
        self.assertIsNone(propose_rewrite(target))
        with self.assertRaisesRegex(RewriteError, "strictly reduce"):
            make_record(target, target)

    def test_invalid_shapes(self):
        invalid = (
            graph(["x", "x"], ("INPUT", "x")),
            graph(["x", "y", "z", "w"], ("INPUT", "x")),
            graph(["x"], ("INPUT", "unknown")),
            graph([], ("CONST", 1)),
            graph(["x"], ("INPUT", "x"), ("IAND", False, 0)),
            graph(["x"], ("INPUT", "x"), ("IOR", 0, 1)),
            graph(["x"], ("INPUT", "x"), ("IXOR", 0, -1)),
            graph(["x"], ("INPUT", "x"), ("GET_FLAG", 0, 0)),
            graph(["x"], ("INPUT", "x"), output=True),
            graph([], *((("CONST", "zero"),) * (MAX_NODES + 1))),
        )
        for bad in invalid:
            with self.subTest(graph=bad), self.assertRaises(RewriteError):
                parse_graph(bad)

    def test_json_numeric_tokens_are_bounded_before_conversion(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "graph.json"
            record = Path(directory) / "record.json"
            missing = Path(directory) / "missing.json"
            valid = make_record(parse_graph(DISTRIBUTED), parse_graph(FACTORED))
            write_record(record, valid)
            original = record.read_bytes()
            for token in ("1.0", "1e0", "1e9999", "1e-9999", "-0.0",
                          "1000", "-1000", "9" * 5000):
                with self.subTest(token=token[:20]):
                    source.write_text('{"output":' + token + '}', encoding="utf-8")
                    with self.assertRaises(RewriteError):
                        read_json(source)
                    with contextlib.redirect_stderr(StringIO()):
                        self.assertEqual(main(["propose", str(source), "--out", str(record)]), 1)
                        self.assertEqual(main(["propose", str(source), "--out", str(missing)]), 1)
                    self.assertEqual(record.read_bytes(), original)
                    self.assertFalse(missing.exists())
            for value in (0, 1, 63, 64, 255):
                source.write_text(json.dumps({"value": value}), encoding="utf-8")
                self.assertEqual(read_json(source), {"value": value})
            self.assertEqual(verify_record(read_json(record)), valid)

    def test_cli_json_framing_refuses_before_publication(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source.json"
            existing = root / "existing.json"
            missing = root / "missing.json"
            original = b"previous published record\n"
            existing.write_bytes(original)
            exact = b'{"value":0}'
            exact += b' ' * (MAX_JSON_BYTES - len(exact))
            source.write_bytes(exact)
            self.assertEqual(read_json(source), {"value": 0})
            malformed = (
                exact + b' ', b'{"before":{"output":0,"output":1}}',
                b'{"proof":{"rows":8,"r\\u006fws":4}}', b'{} {}',
                b'{"name":"\xff"}', b'{"value":', b'[' * 20000 + b']' * 20000,
            )
            for index, data in enumerate(malformed):
                with self.subTest(index=index):
                    source.write_bytes(data)
                    with self.assertRaises((ValueError, UnicodeError, RecursionError)):
                        read_json(source)
                    for args in (["propose", str(source), "--out", str(existing)],
                                 ["propose", str(source), "--out", str(missing)],
                                 ["verify", str(source)]):
                        stdout, stderr = StringIO(), StringIO()
                        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                            self.assertEqual(main(args), 1)
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertIn("rewrite rejected:", stderr.getvalue())
                    self.assertEqual(existing.read_bytes(), original)
                    self.assertEqual(source.read_bytes(), data)
                    self.assertEqual(set(root.iterdir()), {source, existing})

    def test_cli_malformed_and_verified(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "graph.json"
            record = Path(directory) / "record.json"
            for malformed in (b'{"x":0,"x":1}', b'{"a":NaN}',
                              b' ' * (MAX_JSON_BYTES + 1)):
                source.write_bytes(malformed)
                with contextlib.redirect_stderr(StringIO()):
                    self.assertEqual(main(["propose", str(source), "--out", str(record)]), 1)
                self.assertFalse(record.exists())
            source.write_text(json.dumps(DISTRIBUTED), encoding="utf-8")
            output = StringIO()
            with contextlib.redirect_stdout(output):
                self.assertEqual(main(["propose", str(source), "--out", str(record)]), 0)
                self.assertEqual(main(["verify", str(record)]), 0)
            self.assertEqual(output.getvalue().splitlines(),
                             ["verified 8 rows, direct AArch64 count 3 -> 2"] * 2)


if __name__ == "__main__":
    unittest.main()
