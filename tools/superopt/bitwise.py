#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Rank and prove bounded USIR bitwise rewrite proposals offline."""

from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass
import json
from pathlib import Path
import re
import sys
from tempfile import NamedTemporaryFile


OPS = ("IAND", "IOR", "IXOR")
GRAPH_FORMAT = "skrillex.bitwise-dag.v1"
RECORD_FORMAT = "skrillex.bitwise-rewrite.v1"
TARGET = "aarch64-direct-bitwise.v1"
MAX_NODES = 64
MAX_JSON_BYTES = 64 * 1024
MAX_TREE_OPERATIONS = 3
MAX_PER_BANK_KEY = 2
FEATURE_COUNT = 6
IDENTIFIER = re.compile(r"[A-Za-z][A-Za-z0-9_]{0,31}")

Node = tuple[int | str, ...]
Expression = tuple
Features = tuple[int, ...]


class RewriteError(ValueError):
    """Malformed inputs and rejected rewrite proof obligations."""


def _object(raw: object, keys: set[str], context: str) -> dict:
    if type(raw) is not dict or any(type(key) is not str for key in raw) or set(raw) != keys:
        raise RewriteError(f"{context} must have exactly {', '.join(sorted(keys))}")
    return raw


def _index(raw: object, limit: int, context: str) -> int:
    if type(raw) is not int or not 0 <= raw < limit:
        raise RewriteError(f"{context} must refer to an existing earlier node")
    return raw


@dataclass(frozen=True)
class Graph:
    inputs: tuple[str, ...]
    nodes: tuple[Node, ...]
    output: int

    def as_json(self) -> dict:
        return {
            "format": GRAPH_FORMAT,
            "inputs": list(self.inputs),
            "nodes": [list(node) for node in self.nodes],
            "output": self.output,
        }


def parse_graph(raw: object) -> Graph:
    if type(raw) is not dict:
        raise RewriteError("graph must be a built-in dict")
    if any(type(key) is not str for key in raw):
        raise RewriteError("graph keys must be built-in strings")
    graph = _object(raw, {"format", "inputs", "nodes", "output"}, "graph")
    if type(graph["format"]) is not str or graph["format"] != GRAPH_FORMAT:
        raise RewriteError("unknown graph format")
    inputs = graph["inputs"]
    if (type(inputs) is not list or len(inputs) > 3 or
            any(type(name) is not str or not IDENTIFIER.fullmatch(name)
                for name in inputs) or len(set(inputs)) != len(inputs)):
        raise RewriteError("graph inputs must contain at most three unique identifiers")
    nodes = graph["nodes"]
    if type(nodes) is not list or not 1 <= len(nodes) <= MAX_NODES:
        raise RewriteError(f"graph must contain 1 to {MAX_NODES} nodes")
    for index, node in enumerate(nodes):
        if type(node) is not list or not node or type(node[0]) is not str:
            raise RewriteError(f"node {index} must be an opcode followed by operands")
        op = node[0]
        if (op == "INPUT" and len(node) == 2 and
                type(node[1]) is str and node[1] in inputs):
            continue
        if (op == "CONST" and len(node) == 2 and
                type(node[1]) is str and node[1] in ("zero", "ones")):
            continue
        if op in OPS and len(node) == 3:
            for ref in node[1:]:
                _index(ref, index, f"operand of node {index}")
            continue
        raise RewriteError(f"unsupported or malformed node {index}")
    output = _index(graph["output"], len(nodes), "graph output")
    return Graph(tuple(inputs), tuple(tuple(node) for node in nodes), output)


def _bitwise(op: str, left: int, right: int) -> int:
    if op == "IAND":
        return left & right
    if op == "IOR":
        return left | right
    if op == "IXOR":
        return left ^ right
    raise RewriteError(f"unknown bitwise opcode {op}")


def truth_table(graph: Graph) -> int:
    """One result bit per row. Input i is bit i of the row index."""
    truth = 0
    for assignment in range(1 << len(graph.inputs)):
        input_bits = {name: (assignment >> i) & 1
                      for i, name in enumerate(graph.inputs)}
        values = []
        for node in graph.nodes:
            op, operand, *rest = node
            if op == "INPUT":
                value = input_bits[operand]
            elif op == "CONST":
                value = int(operand == "ones")
            else:
                value = _bitwise(op, values[operand], values[rest[0]])
            values.append(value)
        truth |= values[graph.output] << assignment
    return truth


def _features(graph: Graph) -> Features:
    frontier = [graph.output]
    uses = defaultdict(int)
    while frontier:
        index = frontier.pop()
        uses[index] += 1
        if uses[index] == 1 and graph.nodes[index][0] in OPS:
            frontier.extend(graph.nodes[index][1:])
    depths = {}
    counts = dict.fromkeys(OPS, 0)
    constants = 0
    for index in sorted(uses):
        op, *args = graph.nodes[index]
        if op in OPS:
            counts[op] += 1
            depths[index] = 1 + max(depths[arg] for arg in args)
        else:
            constants += op == "CONST"
            depths[index] = 0
    return (*counts.values(), depths[graph.output],
            sum(count - 1 for count in uses.values()), constants)


def direct_instruction_count(graph: Graph) -> int:
    """One AND/ORR/EOR per reachable operation in direct register lowering."""
    return sum(_features(graph)[:len(OPS)])


def _graph_from_expression(inputs: tuple[str, ...], expression: Expression) -> Graph:
    indices = {}
    nodes = []

    def add(expr: Expression) -> int:
        if expr in indices:
            return indices[expr]
        op, *args = expr
        node = (op, *(add(child) for child in args)) if op in OPS else expr
        indices[expr] = len(nodes)
        nodes.append(node)
        return indices[expr]

    output = add(expression)
    return Graph(inputs, tuple(nodes), output)


def candidate_graphs(inputs: tuple[str, ...]) -> tuple[Graph, ...]:
    """Bounded tree enumeration, with syntactically shared subexpressions encoded once."""
    rows = 1 << len(inputs)
    leaf_bank = [(("INPUT", name), sum(1 << row for row in range(rows)
                                     if (row >> i) & 1))
                 for i, name in enumerate(inputs)]
    leaf_bank.extend(((("CONST", "zero"), 0), (("CONST", "ones"), (1 << rows) - 1)))
    banks = [leaf_bank]
    for count in range(1, MAX_TREE_OPERATIONS + 1):
        bank = defaultdict(list)
        for left_count in range(count):
            for left, lhs in banks[left_count]:
                for right, rhs in banks[count - left_count - 1]:
                    ordered = tuple(sorted((left, right)))
                    for op in OPS:
                        truth = _bitwise(op, lhs, rhs)
                        key = (op, truth)
                        expression = (op, *ordered)
                        if len(bank[key]) < MAX_PER_BANK_KEY and expression not in bank[key]:
                            bank[key].append(expression)
        banks.append([(expression, truth)
                      for (_, truth), expressions in sorted(bank.items())
                      for expression in expressions])
    return tuple(_graph_from_expression(inputs, expression)
                 for bank in banks for expression, _ in bank)


@dataclass(frozen=True)
class Ranker:
    weights: Features
    training_pairs: int

    def score(self, features: Features) -> int:
        return sum(weight * value for weight, value in zip(self.weights, features))


def train_ranker(candidates: tuple[Graph, ...]) -> Ranker:
    """Train a deterministic pairwise perceptron on labeled direct instruction counts."""
    groups = defaultdict(list)
    for graph in candidates:
        features = _features(graph)
        cost = sum(features[:len(OPS)])
        key = (cost, graph.nodes[graph.output][0])
        if len(groups[key]) < 4 and features not in groups[key]:
            groups[key].append(features)
    examples = [(cost, features) for (cost, _), group in sorted(groups.items())
                for features in group]
    pairs = [tuple(a - b for a, b in zip(low, high))
             for low_cost, low in examples for high_cost, high in examples
             if low_cost < high_cost]
    weights = [0] * FEATURE_COUNT
    for _ in range(8):
        for delta in pairs:
            if sum(weight * feature for weight, feature in zip(weights, delta)) <= 0:
                for i, value in enumerate(delta):
                    weights[i] += value
    return Ranker(tuple(weights), len(pairs))


def prove_rewrite(before: Graph, after: Graph) -> dict[str, int]:
    if before.inputs != after.inputs:
        raise RewriteError("rewrite changes the declared input signature")
    truth = truth_table(before)
    if truth_table(after) != truth:
        raise RewriteError("rewrite changes at least one truth-table row")
    before_cost = direct_instruction_count(before)
    after_cost = direct_instruction_count(after)
    if after_cost >= before_cost:
        raise RewriteError("rewrite must strictly reduce the direct AArch64 instruction count")
    return {
        "truth_table": truth,
        "rows": 1 << len(before.inputs),
        "before_instructions": before_cost,
        "after_instructions": after_cost,
    }


def make_record(before: Graph, after: Graph) -> dict:
    return {
        "format": RECORD_FORMAT,
        "target": TARGET,
        "before": before.as_json(),
        "after": after.as_json(),
        "proof": prove_rewrite(before, after),
    }


def propose_rewrite(before: Graph) -> dict | None:
    candidates = candidate_graphs(before.inputs)
    ranker = train_ranker(candidates)
    ranked = sorted(candidates, key=lambda g: -ranker.score(_features(g)))
    for candidate in ranked:
        try:
            return make_record(before, candidate)
        except RewriteError:
            continue
    return None


def verify_record(raw: object) -> dict:
    record = _object(raw, {"format", "target", "before", "after", "proof"}, "record")
    if (type(record["format"]) is not str or type(record["target"]) is not str or
            record["format"] != RECORD_FORMAT or record["target"] != TARGET):
        raise RewriteError("unknown rewrite format or target cost model")
    expected = make_record(parse_graph(record["before"]), parse_graph(record["after"]))
    proof = _object(record["proof"], set(expected["proof"]), "proof")
    if any(type(value) is not int for value in proof.values()) or proof != expected["proof"]:
        raise RewriteError("stored proof does not match the recomputed result")
    return expected


def _unique_pairs(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise RewriteError(f"duplicate JSON key {key}")
        result[key] = value
    return result


def _reject_json_constant(value: str) -> None:
    raise RewriteError(f"invalid JSON constant {value}")


def _bounded_json_int(value: str) -> int:
    # Graph indices and proof counts fit in three decimal digits (truth table <= 255).
    if len(value.removeprefix("-")) > 3:
        raise RewriteError("integer JSON token exceeds bitwise schema bounds")
    return int(value)


def _reject_json_float(value: str) -> None:
    raise RewriteError("floating-point JSON tokens are unsupported")


def read_json(path: Path) -> object:
    with path.open("rb") as source:
        data = source.read(MAX_JSON_BYTES + 1)
    if len(data) > MAX_JSON_BYTES:
        raise RewriteError("input exceeds the JSON size limit")
    return json.loads(data.decode("utf-8"), object_pairs_hook=_unique_pairs,
                      parse_constant=_reject_json_constant,
                      parse_int=_bounded_json_int, parse_float=_reject_json_float)


def write_record(path: Path, record: object) -> None:
    proof = verify_record(record)
    temp = None
    try:
        with NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n",
                                dir=path.parent, delete=False) as output:
            temp = Path(output.name)
            json.dump(proof, output, indent=2, sort_keys=True)
            output.write("\n")
        temp.replace(path)
    finally:
        if temp is not None:
            temp.unlink(missing_ok=True)


def _require_distinct_source(source: Path, output: Path) -> None:
    """Refuse stable path aliases before reading or publishing a proposal."""
    try:
        if source.resolve() == output.resolve():
            raise RewriteError("output aliases source graph")
    except RuntimeError as error:
        # Python versions before 3.13 can report a symlink loop this way.
        raise RewriteError("cannot resolve source or output path") from error
    try:
        if source.samefile(output):
            raise RewriteError("output aliases source graph")
    except FileNotFoundError:
        # A new output is allowed; a missing source fails during read_json.
        pass


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest="command", required=True)
    propose = subs.add_parser("propose")
    propose.add_argument("graph", type=Path)
    propose.add_argument("--out", type=Path, required=True)
    verify = subs.add_parser("verify")
    verify.add_argument("record", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "propose":
            _require_distinct_source(args.graph, args.out)
            record = propose_rewrite(parse_graph(read_json(args.graph)))
            if record is None:
                print("no verified improvement within the candidate bounds")
                return 3
            write_record(args.out, record)
        else:
            record = verify_record(read_json(args.record))
        proof = record["proof"]
        print(f"verified {proof['rows']} rows, "
              f"direct AArch64 count {proof['before_instructions']} -> "
              f"{proof['after_instructions']}")
        return 0
    except (OSError, UnicodeError, ValueError, RecursionError) as error:
        print(f"rewrite rejected: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
