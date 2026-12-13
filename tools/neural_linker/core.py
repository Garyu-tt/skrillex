#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Train, synthesize, prove, learn, and persist a bounded Neural Linker.

The learned policy is deliberately advisory. It orders a bounded candidate
space; an exhaustive bitwise verifier is the only component allowed to
promote a candidate into verified knowledge.
"""

from __future__ import annotations

from copy import deepcopy
from dataclasses import dataclass, replace
from functools import lru_cache
from hashlib import sha256
import json
from pathlib import Path
import re
from typing import Iterable, Sequence

from tools.superopt.bitwise import (
    GRAPH_FORMAT,
    MAX_TREE_OPERATIONS,
    Graph,
    RewriteError,
    _features,
    candidate_graphs,
    direct_instruction_count,
    make_record,
    parse_graph,
    truth_table,
)

from .knowledge import (
    STORE_FORMAT,
    canonical_bytes,
    content_digest,
    validate_store,
)


TASK_FORMAT = "skrillex.neural-link-task.v1"
FEATURE_SCHEMA = "skrillex.contextual-bitwise-features.v1"
TRAINER = "skrillex.averaged-pairwise-perceptron.v1"
SOURCE_SEMANTICS = "skrillex.x86-64-bitwise-dataflow.v1"
VERIFIER = "skrillex.exhaustive-bitwise-verifier.v1"
GENERATOR = "skrillex.bitwise-enumerator.depth3.v1"
EMITTER_ABI = "skrillex.usir-aarch64-machine.v1"
FEATURE_COUNT = 9
MODEL_EPOCHS = 30
NEGATIVE_SAMPLE_COUNT = 12
EQUIVALENT_SAMPLE_COUNT = 4
ZERO_DIGEST = "0" * 64

_TASK_ID = re.compile(r"[a-z0-9][a-z0-9_.-]{0,95}")
_HEX_BYTES = re.compile(r"(?:[0-9a-f]{2})+")
_HEX_DIGEST = re.compile(r"[0-9a-f]{64}")
_INPUT_NAMES = ("x", "y", "z")

# The v1 source boundary is intentionally narrow. This exact block is lifted
# again by the C regression and compared as a full UsirMachine before its
# learned replacement is allowed into a native AArch64 build. Admitting a
# caller-supplied graph for arbitrary bytes would make the graph, not x86, the
# source of truth.
QUALIFIED_TASK_ID = "x86-64.absorption-and.r64"
QUALIFIED_X86_HEX = "4889f84821f04809f84821f0"
QUALIFIED_GUEST_PC = 0x400000
QUALIFIED_SOURCE = {
    "format": GRAPH_FORMAT,
    "inputs": ["x", "y", "z"],
    "nodes": [
        ["INPUT", "x"],
        ["INPUT", "y"],
        ["INPUT", "z"],
        ["IAND", 0, 1],
        ["IOR", 3, 0],
        ["IAND", 4, 1],
    ],
    "output": 5,
}
QUALIFIED_SOURCE_TRUTH = 0x88
QUALIFIED_INPUT_REGISTERS = (7, 6, 2)
QUALIFIED_OUTPUT_REGISTER = 0


def _contract(version: str, description: object) -> str:
    return f"{version}:{content_digest(description)}"


CONTRACTS = {
    "candidate_generator": _contract(GENERATOR, {
        "operations": ["IAND", "IOR", "IXOR"],
        "constants": ["zero", "ones"],
        "max_inputs": 3,
        "max_tree_operations": MAX_TREE_OPERATIONS,
        "per_bank_key": 2,
    }),
    "emitter_abi": _contract(EMITTER_ABI, {
        "machine": "UsirMachine*",
        "width": 64,
        "flags": "x86-logical-result-v1",
    }),
    "feature_schema": _contract(FEATURE_SCHEMA, [
        "iand_count", "ior_count", "ixor_count", "depth", "reuses",
        "constants", "direct_cost", "probe_matches", "probe_mismatches",
    ]),
    "graph_schema": _contract(GRAPH_FORMAT, {
        "inputs": 3, "nodes": 64, "topological": True,
    }),
    "source_semantics": _contract(SOURCE_SEMANTICS, {
        "architecture": "x86-64", "mode": "long", "width": 64,
        "observables": ["registers", "flags", "defined_flags", "next_pc"],
        "admission": "qualified-exact-block-v1",
        "x86_sha256": sha256(bytes.fromhex(QUALIFIED_X86_HEX)).hexdigest(),
        "source_graph_digest": content_digest(QUALIFIED_SOURCE),
    }),
    "target_cost": _contract("aarch64-direct-bitwise.v1", {
        "IAND": 1, "IOR": 1, "IXOR": 1,
    }),
    "trainer": _contract(TRAINER, {
        "epochs": MODEL_EPOCHS,
        "negative_sample_count": NEGATIVE_SAMPLE_COUNT,
        "equivalent_sample_count": EQUIVALENT_SAMPLE_COUNT,
        "tie_break": "canonical-sha256",
    }),
    "verifier": _contract(VERIFIER, {
        "method": "all one-bit assignments",
        "bitwise_width_independent": True,
        "requires_strict_cost_reduction": True,
    }),
}


class LinkerError(ValueError):
    """The bounded linker input, model, or verified record is invalid."""


@dataclass(frozen=True)
class LinkTask:
    task_id: str
    inputs: tuple[str, ...]
    source: Graph
    source_truth: int
    x86_bytes: bytes
    guest_pc: int
    input_registers: tuple[int, ...]
    output_register: int
    width: int
    flag_policy: str

    @property
    def next_pc(self) -> int:
        return self.guest_pc + len(self.x86_bytes)

    @property
    def source_cost(self) -> int:
        return direct_instruction_count(self.source)

    def semantic_payload(self) -> dict:
        return {
            "format": TASK_FORMAT,
            "task_id": self.task_id,
            "inputs": list(self.inputs),
            "source": self.source.as_json(),
            "source_truth": self.source_truth,
            "x86_bytes": self.x86_bytes.hex(),
            "guest_pc": self.guest_pc,
            "input_registers": list(self.input_registers),
            "output_register": self.output_register,
            "width": self.width,
            "flag_policy": self.flag_policy,
        }

    @property
    def source_digest(self) -> str:
        return content_digest(self.semantic_payload())

    @property
    def semantic_id(self) -> str:
        return content_digest({
            "contracts": content_digest(CONTRACTS),
            "source": self.semantic_payload(),
        })


@dataclass(frozen=True)
class Candidate:
    graph: Graph
    identity: str
    semantic_truth: int
    structural: tuple[int, ...]
    cost: int


@dataclass(frozen=True)
class PolicyModel:
    weights: tuple[int, ...]
    epochs: int
    pairs_seen: int
    updates: int
    training_digest: str
    held_out_digest: str

    def __post_init__(self) -> None:
        if len(self.weights) != FEATURE_COUNT:
            raise LinkerError("policy weight count does not match the feature schema")
        if any(type(weight) is not int for weight in self.weights):
            raise LinkerError("policy weights must be integers")
        if min(self.epochs, self.pairs_seen, self.updates) < 0:
            raise LinkerError("policy counters must be nonnegative")

    def score(self, features: Sequence[int]) -> int:
        if len(features) != FEATURE_COUNT:
            raise LinkerError("candidate feature count does not match the model")
        return sum(weight * value for weight, value in zip(self.weights, features))

    @property
    def identity(self) -> str:
        return content_digest({
            "format": TRAINER,
            "weights": list(self.weights),
            "epochs": self.epochs,
            "pairs_seen": self.pairs_seen,
            "updates": self.updates,
            "training_digest": self.training_digest,
            "held_out_digest": self.held_out_digest,
        })

    def as_store(self, checkpoint_generation: int = 0) -> dict:
        return {
            "weights": list(self.weights),
            "epochs": self.epochs,
            "pairs_seen": self.pairs_seen,
            "updates": self.updates,
            "feature_count": FEATURE_COUNT,
            "training_digest": self.training_digest,
            "held_out_digest": self.held_out_digest,
            "checkpoint_generation": checkpoint_generation,
        }

    @classmethod
    def from_store(cls, raw: object) -> "PolicyModel":
        if type(raw) is not dict:
            raise LinkerError("stored model must be an object")
        expected = {
            "weights", "epochs", "pairs_seen", "updates", "feature_count",
            "training_digest", "held_out_digest", "checkpoint_generation",
        }
        if set(raw) != expected or raw["feature_count"] != FEATURE_COUNT:
            raise LinkerError("stored model schema does not match this linker")
        return cls(tuple(raw["weights"]), raw["epochs"], raw["pairs_seen"],
                   raw["updates"], raw["training_digest"],
                   raw["held_out_digest"])


@dataclass(frozen=True)
class SearchResult:
    candidate: Graph
    proof: dict[str, int]
    proof_gate_candidates: int
    counterexamples: tuple[int, ...]
    attempts: tuple[dict, ...]
    model: PolicyModel
    first_verified_candidate: int
    cache_hit: bool = False


def _task_object(raw: object) -> dict:
    expected = {
        "format", "task_id", "inputs", "source", "source_truth",
        "x86_bytes", "guest_pc", "input_registers", "output_register",
        "width", "flag_policy",
    }
    if type(raw) is not dict or set(raw) != expected:
        raise LinkerError("link task has unknown or missing fields")
    return raw


def parse_task(raw: object) -> LinkTask:
    data = _task_object(raw)
    if data["format"] != TASK_FORMAT:
        raise LinkerError("unknown link task format")
    task_id = data["task_id"]
    if not isinstance(task_id, str) or not _TASK_ID.fullmatch(task_id):
        raise LinkerError("invalid task identifier")
    inputs = data["inputs"]
    if (type(inputs) is not list or not 1 <= len(inputs) <= 3 or
            tuple(inputs) != _INPUT_NAMES[:len(inputs)]):
        raise LinkerError("task inputs must be the canonical x, y, z prefix")
    try:
        source = parse_graph(data["source"])
    except (RewriteError, TypeError) as error:
        raise LinkerError(f"invalid task source graph: {error}") from error
    if source.inputs != tuple(inputs):
        raise LinkerError("task source graph changes the input signature")
    source_truth = data["source_truth"]
    rows = 1 << len(inputs)
    if (type(source_truth) is not int or not 0 <= source_truth < (1 << rows) or
            truth_table(source) != source_truth):
        raise LinkerError("task source truth table does not match its graph")
    encoded = data["x86_bytes"]
    if (not isinstance(encoded, str) or not 2 <= len(encoded) <= 128 or
            not _HEX_BYTES.fullmatch(encoded)):
        raise LinkerError("task x86 bytes must be bounded lowercase hexadecimal")
    x86_bytes = bytes.fromhex(encoded)
    guest_pc = data["guest_pc"]
    if type(guest_pc) is not int or not 0 <= guest_pc <= (1 << 64) - len(x86_bytes):
        raise LinkerError("task guest PC is outside the 64-bit address space")
    registers = data["input_registers"]
    if (type(registers) is not list or len(registers) != len(inputs) or
            any(type(index) is not int or not 0 <= index < 32 for index in registers) or
            len(set(registers)) != len(registers)):
        raise LinkerError("task input registers must be distinct machine registers")
    output = data["output_register"]
    if type(output) is not int or not 0 <= output < 32:
        raise LinkerError("task output register is invalid")
    if data["width"] != 64:
        raise LinkerError("the first Neural Linker slice supports only 64-bit values")
    if data["flag_policy"] != "x86-logical-result-v1":
        raise LinkerError("the first Neural Linker slice requires logical-result flags")
    task = LinkTask(task_id, tuple(inputs), source, source_truth, x86_bytes,
                    guest_pc, tuple(registers), output, 64,
                    data["flag_policy"])
    if (task.task_id != QUALIFIED_TASK_ID or
            task.inputs != _INPUT_NAMES or
            task.source.as_json() != QUALIFIED_SOURCE or
            task.source_truth != QUALIFIED_SOURCE_TRUTH or
            task.x86_bytes.hex() != QUALIFIED_X86_HEX or
            task.guest_pc != QUALIFIED_GUEST_PC or
            task.input_registers != QUALIFIED_INPUT_REGISTERS or
            task.output_register != QUALIFIED_OUTPUT_REGISTER):
        raise LinkerError(
            "v1 admits only the exact independently qualified x86-64 "
            "absorption block")
    return task


def _unique_pairs(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise LinkerError(f"duplicate JSON key {key}")
        result[key] = value
    return result


def _reject_constant(value: str) -> None:
    raise LinkerError(f"invalid JSON constant {value}")


def load_task(path: str | Path) -> LinkTask:
    source = Path(path)
    try:
        data = source.read_bytes()
    except OSError as error:
        raise LinkerError(f"cannot read link task: {error}") from error
    if len(data) > 64 * 1024:
        raise LinkerError("link task exceeds the size limit")
    try:
        raw = json.loads(data.decode("utf-8"), object_pairs_hook=_unique_pairs,
                         parse_constant=_reject_constant)
    except (UnicodeError, json.JSONDecodeError, RecursionError) as error:
        raise LinkerError(f"invalid link task JSON: {error}") from error
    return parse_task(raw)


def _candidate(graph: Graph) -> Candidate:
    return Candidate(graph, content_digest(graph.as_json()), truth_table(graph),
                     _features(graph), direct_instruction_count(graph))


@lru_cache(maxsize=8)
def candidate_corpus(inputs: tuple[str, ...]) -> tuple[Candidate, ...]:
    if not 1 <= len(inputs) <= 3 or inputs != _INPUT_NAMES[:len(inputs)]:
        raise LinkerError("candidate corpus requires canonical input names")
    return tuple(_candidate(graph) for graph in candidate_graphs(inputs))


def contextual_features(candidate: Candidate, target_truth: int,
                        probes: Sequence[int]) -> tuple[int, ...]:
    rows = 1 << len(candidate.graph.inputs)
    if (not probes or any(type(row) is not int or not 0 <= row < rows
                          for row in probes) or len(set(probes)) != len(probes)):
        raise LinkerError("probe rows must be unique in-range assignments")
    matches = sum(((candidate.semantic_truth >> row) & 1) ==
                  ((target_truth >> row) & 1) for row in probes)
    return (*candidate.structural, candidate.cost, matches,
            len(probes) - matches)


@lru_cache(maxsize=1)
def held_out_semantics() -> tuple[tuple[int, int], ...]:
    """All available one-operation semantics, excluded at every arity."""
    held_out = []
    for count in range(1, 4):
        groups: dict[int, list[Candidate]] = {}
        for candidate in candidate_corpus(_INPUT_NAMES[:count]):
            groups.setdefault(candidate.semantic_truth, []).append(candidate)
        for semantic_truth, candidates in groups.items():
            if min(candidate.cost for candidate in candidates) == 1:
                held_out.append((count, semantic_truth))
    return tuple(sorted(held_out))


def _training_pairs() -> tuple[tuple[int, ...], ...]:
    held_out = set(held_out_semantics())
    pairs: list[tuple[int, ...]] = []
    for input_count in range(1, 4):
        corpus = candidate_corpus(_INPUT_NAMES[:input_count])
        ordered = sorted(corpus, key=lambda item: item.identity)
        groups: dict[int, list[Candidate]] = {}
        for candidate in corpus:
            groups.setdefault(candidate.semantic_truth, []).append(candidate)
        contexts: tuple[tuple[int, ...], ...] = (
            (0,), (0, (1 << input_count) - 1), tuple(range(1 << input_count)),
        )
        for target_truth in sorted(groups):
            if (input_count, target_truth) in held_out:
                continue
            equivalents = groups[target_truth]
            positive = min(equivalents,
                           key=lambda item: (item.cost, len(item.graph.nodes),
                                             item.identity))
            costly = sorted((item for item in equivalents if item != positive),
                            key=lambda item: (-item.cost, item.identity))[
                                :EQUIVALENT_SAMPLE_COUNT]
            negatives = [item for item in ordered
                         if item.semantic_truth != target_truth][
                             :NEGATIVE_SAMPLE_COUNT]
            for probes in contexts:
                positive_features = contextual_features(positive, target_truth,
                                                        probes)
                for negative in (*negatives, *costly):
                    negative_features = contextual_features(negative,
                                                            target_truth, probes)
                    pairs.append(tuple(left - right for left, right in
                                       zip(positive_features,
                                           negative_features)))
    return tuple(pairs)


@lru_cache(maxsize=1)
def train_policy() -> PolicyModel:
    """Train an averaged pairwise perceptron without any held-out semantics."""
    pairs = _training_pairs()
    weights = [0] * FEATURE_COUNT
    totals = [0] * FEATURE_COUNT
    updates = 0
    steps = 0
    for _ in range(MODEL_EPOCHS):
        for delta in pairs:
            if sum(weight * value for weight, value in zip(weights, delta)) <= 0:
                weights = [weight + value for weight, value in
                           zip(weights, delta)]
                updates += 1
            totals = [total + weight for total, weight in zip(totals, weights)]
            steps += 1
    averaged = tuple(round(total / steps) for total in totals)
    training_hash = sha256()
    training_hash.update(CONTRACTS["feature_schema"].encode("ascii"))
    training_hash.update(b"\n")
    for pair in pairs:
        training_hash.update(",".join(str(value) for value in pair).encode("ascii"))
        training_hash.update(b"\n")
    training_digest = training_hash.hexdigest()
    held_out_digest = content_digest([
        {"input_count": count, "truth_table": semantic_truth}
        for count, semantic_truth in held_out_semantics()
    ])
    return PolicyModel(averaged, MODEL_EPOCHS, len(pairs) * MODEL_EPOCHS,
                       updates, training_digest, held_out_digest)


def untrained_policy() -> PolicyModel:
    return PolicyModel((0,) * FEATURE_COUNT, 0, 0, 0, ZERO_DIGEST,
                       content_digest([
                           {"input_count": count, "truth_table": truth}
                           for count, truth in held_out_semantics()
                       ]))


def _counterexample(target_truth: int, candidate_truth: int,
                    input_count: int) -> int | None:
    difference = target_truth ^ candidate_truth
    for row in range(1 << input_count):
        if (difference >> row) & 1:
            return row
    return None


def _online_update(model: PolicyModel, positive: Candidate,
                   negatives: Iterable[Candidate], target_truth: int,
                   input_count: int) -> PolicyModel:
    # Learn in the same initially sparse context in which an unknown task is
    # first encountered. A small margin turns a merely lucky ordering into a
    # durable preference without granting the model any proof authority.
    probes = (0,)
    positive_features = contextual_features(positive, target_truth, probes)
    weights = list(model.weights)
    updates = model.updates
    seen: set[str] = set()
    for negative in negatives:
        if negative.identity in seen or negative.identity == positive.identity:
            continue
        seen.add(negative.identity)
        negative_features = contextual_features(negative, target_truth, probes)
        delta = tuple(left - right for left, right in
                      zip(positive_features, negative_features))
        if sum(weight * value for weight, value in zip(weights, delta)) < 4:
            weights = [weight + value for weight, value in zip(weights, delta)]
            updates += 1
    return replace(model, weights=tuple(weights), updates=updates,
                   pairs_seen=model.pairs_seen + len(seen))


def _search(target_truth: int, inputs: tuple[str, ...], source_cost: int,
            model: PolicyModel, experimental: Graph | None = None) -> SearchResult:
    corpus = candidate_corpus(inputs)
    target_costs = [candidate.cost for candidate in corpus
                    if candidate.semantic_truth == target_truth]
    if not target_costs:
        raise LinkerError("target semantics are outside the candidate corpus")
    minimum_target_cost = min(target_costs)
    remaining = {candidate.identity: candidate for candidate in corpus}
    probes = [0]
    counterexamples: list[int] = []
    attempts: list[dict] = []
    attempted_candidates: list[Candidate] = []
    best: Candidate | None = None
    first_verified_candidate = 0
    ranking: list[Candidate] = []
    ranking_signature: tuple[tuple[int, ...], int | None] | None = None

    experimental_candidate: Candidate | None = None
    if experimental is not None:
        if experimental.inputs != inputs:
            raise LinkerError("experimental candidate changes the input signature")
        experimental_candidate = _candidate(experimental)

    while remaining or experimental_candidate is not None:
        signature = (tuple(probes), best.cost if best else None)
        if experimental_candidate is not None:
            current = experimental_candidate
            experimental_candidate = None
            remaining.pop(current.identity, None)
        else:
            if signature != ranking_signature:
                eligible = [candidate for candidate in remaining.values()
                            if best is None or candidate.cost < best.cost]
                ranking = sorted(
                    eligible,
                    key=lambda item: (
                        -model.score(contextual_features(item, target_truth,
                                                         probes)),
                        item.identity,
                    ),
                    reverse=True,
                )
                # With this order pop() returns the best (-score, digest) pair.
                ranking_signature = signature
            if not ranking:
                break
            current = ranking.pop()
            if current.identity not in remaining:
                continue
            del remaining[current.identity]

        features = contextual_features(current, target_truth, probes)
        score = model.score(features)
        mismatch = _counterexample(target_truth, current.semantic_truth,
                                   len(inputs))
        attempt = {
            "candidate_id": current.identity,
            "cost": current.cost,
            "score": score,
        }
        attempted_candidates.append(current)
        if mismatch is not None:
            attempt["outcome"] = "counterexample"
            attempt["counterexample"] = mismatch
            if mismatch not in probes:
                probes.append(mismatch)
                counterexamples.append(mismatch)
                ranking_signature = None
            attempts.append(attempt)
            continue

        probes = list(range(1 << len(inputs)))
        ranking_signature = None
        if current.cost >= source_cost:
            attempt["outcome"] = "equivalent-not-improving"
            attempts.append(attempt)
            continue
        attempt["outcome"] = "verified"
        attempts.append(attempt)
        if not first_verified_candidate:
            first_verified_candidate = len(attempts)
        if best is None or current.cost < best.cost:
            best = current
        # This target-specific lower bound also handles input and constant
        # semantics, whose optimum is a zero-operation leaf.
        if best.cost == minimum_target_cost:
            break

    if best is None:
        raise LinkerError("no strictly improving verified candidate exists within bounds")
    proof = {
        "truth_table": target_truth,
        "rows": 1 << len(inputs),
        "before_instructions": source_cost,
        "after_instructions": best.cost,
    }
    learned = _online_update(model, best, attempted_candidates, target_truth,
                             len(inputs))
    return SearchResult(best.graph, proof, len(attempts),
                        tuple(counterexamples), tuple(attempts), learned,
                        first_verified_candidate)


def synthesize_task(task: LinkTask, model: PolicyModel,
                    experimental: Graph | None = None) -> SearchResult:
    result = _search(task.source_truth, task.inputs, task.source_cost, model,
                     experimental)
    record = make_record(task.source, result.candidate)
    if record["proof"] != result.proof:
        raise LinkerError("independent rewrite proof disagrees with search proof")
    return replace(result, proof=record["proof"])


def _entry_graph(entry: dict) -> Graph:
    try:
        return parse_graph(entry["candidate"])
    except (KeyError, RewriteError, TypeError) as error:
        raise LinkerError(f"stored candidate graph is invalid: {error}") from error


def verify_knowledge_entry(task: LinkTask, entry: object) -> Graph:
    expected = {
        "state", "task_id", "semantic_id", "source_digest", "candidate_id",
        "source_binding", "candidate", "proof", "contract_digest",
        "selection_model_digest", "learned_model_digest",
        "proof_gate_candidates", "counterexamples", "constraints",
        "performance",
    }
    if type(entry) is not dict or set(entry) != expected:
        raise LinkerError("verified entry has unknown or missing fields")
    if entry["state"] != "verified" or entry["task_id"] != task.task_id:
        raise LinkerError("verified entry identity is invalid")
    if (entry["semantic_id"] != task.semantic_id or
            entry["source_digest"] != task.source_digest or
            entry["contract_digest"] != content_digest(CONTRACTS)):
        raise LinkerError("verified entry is stale for this source or contract")
    if entry["source_binding"] != source_binding(task):
        raise LinkerError("verified entry is not bound to the qualified x86 source")
    if (not isinstance(entry["selection_model_digest"], str) or
            not _HEX_DIGEST.fullmatch(entry["selection_model_digest"]) or
            not isinstance(entry["learned_model_digest"], str) or
            not _HEX_DIGEST.fullmatch(entry["learned_model_digest"])):
        raise LinkerError("verified entry model provenance is invalid")
    candidate = _entry_graph(entry)
    if content_digest(candidate.as_json()) != entry["candidate_id"]:
        raise LinkerError("verified candidate identity mismatch")
    record = make_record(task.source, candidate)
    if record["proof"] != entry["proof"]:
        raise LinkerError("verified entry proof does not recompute")
    if entry["constraints"] != {
            "width": 64, "flag_policy": task.flag_policy,
            "input_registers": list(task.input_registers),
            "output_register": task.output_register,
            "next_pc": task.next_pc,
    }:
        raise LinkerError("verified entry execution constraints are invalid")
    count = entry["proof_gate_candidates"]
    counterexamples = entry["counterexamples"]
    performance = entry["performance"]
    expected_performance_fields = {
        "untrained_proof_gate_candidates", "trained_proof_gate_candidates",
        "first_verified_candidate", "source_instructions",
        "target_instructions",
    }
    rows = 1 << len(task.inputs)
    if (type(count) is not int or count <= 0 or
            type(counterexamples) is not list or
            any(type(row) is not int or not 0 <= row < rows
                for row in counterexamples) or
            len(counterexamples) != len(set(counterexamples)) or
            len(counterexamples) > count):
        raise LinkerError("verified proof-gate history is invalid")
    if (type(performance) is not dict or
            set(performance) != expected_performance_fields or
            any(type(value) is not int or value < 0
                for value in performance.values()) or
            performance["trained_proof_gate_candidates"] != count or
            not 1 <= performance["first_verified_candidate"] <= count or
            performance["untrained_proof_gate_candidates"] <= 0 or
            performance["source_instructions"] != task.source_cost or
            performance["target_instructions"] !=
            record["proof"]["after_instructions"]):
        raise LinkerError("verified performance evidence is invalid")
    return candidate


def source_binding(task: LinkTask) -> dict[str, str]:
    """Return the exact v1 source admission evidence persisted with a recipe."""
    return {
        "format": "skrillex.qualified-x64-source-binding.v1",
        "admission": "qualified-exact-x86-block-v1",
        "x86_sha256": sha256(task.x86_bytes).hexdigest(),
        "source_graph_digest": content_digest(task.source.as_json()),
        "task_source_digest": task.source_digest,
        "independent_gate": "tests/neural_linker_native.c:full-machine-v1",
    }


def make_initial_payload(model: PolicyModel | None = None) -> dict:
    if model is None:
        model = train_policy()
    return {
        "format": STORE_FORMAT,
        "generation": 0,
        "parent_digest": ZERO_DIGEST,
        "contracts": deepcopy(CONTRACTS),
        "model": model.as_store(0),
        "experimental": {},
        "verified": {},
        "rejected": [],
        "metrics": {
            "cache_hits": 0,
            "counterexamples": 0,
            "training_runs": int(model.epochs > 0),
            "proof_gate_candidates": 0,
        },
        "events": [],
    }


def _verified_entry(task: LinkTask, result: SearchResult,
                    baseline_candidates: int,
                    selection_model_digest: str) -> dict:
    candidate_id = content_digest(result.candidate.as_json())
    return {
        "state": "verified",
        "task_id": task.task_id,
        "semantic_id": task.semantic_id,
        "source_digest": task.source_digest,
        "source_binding": source_binding(task),
        "candidate_id": candidate_id,
        "candidate": result.candidate.as_json(),
        "proof": deepcopy(result.proof),
        "contract_digest": content_digest(CONTRACTS),
        "selection_model_digest": selection_model_digest,
        "learned_model_digest": result.model.identity,
        "proof_gate_candidates": result.proof_gate_candidates,
        "counterexamples": list(result.counterexamples),
        "constraints": {
            "width": 64,
            "flag_policy": task.flag_policy,
            "input_registers": list(task.input_registers),
            "output_register": task.output_register,
            "next_pc": task.next_pc,
        },
        "performance": {
            "untrained_proof_gate_candidates": baseline_candidates,
            "trained_proof_gate_candidates": result.proof_gate_candidates,
            "first_verified_candidate": result.first_verified_candidate,
            "source_instructions": task.source_cost,
            "target_instructions": result.proof["after_instructions"],
        },
    }


def learn_task(payload: object, task: LinkTask,
               seed_experimental: Graph | None = None) -> tuple[dict, SearchResult]:
    if type(payload) is not dict:
        raise LinkerError("knowledge payload must be an object")
    if "integrity" in payload:
        store = validate_store(payload, CONTRACTS)
        del store["integrity"]
    else:
        store = deepcopy(payload)
    if store.get("contracts") != CONTRACTS:
        raise LinkerError("knowledge contracts do not match this linker")
    verified = store.get("verified")
    if type(verified) is not dict:
        raise LinkerError("knowledge verified section is invalid")
    existing = verified.get(task.semantic_id)
    model = PolicyModel.from_store(store.get("model"))
    if existing is not None:
        candidate = verify_knowledge_entry(task, existing)
        store["metrics"]["cache_hits"] += 1
        result = SearchResult(candidate, deepcopy(existing["proof"]), 0, (), (),
                              model, 0, True)
        return store, result

    experimental = seed_experimental
    stored_experiment = store.get("experimental", {}).get(task.semantic_id)
    if stored_experiment is not None:
        if (type(stored_experiment) is not dict or
                set(stored_experiment) != {"state", "task_id", "candidate"} or
                stored_experiment["state"] != "experimental" or
                stored_experiment["task_id"] != task.task_id):
            raise LinkerError("stored experimental entry is malformed")
        experimental = _entry_graph(stored_experiment)

    baseline = synthesize_task(task, untrained_policy())
    result = synthesize_task(task, model, experimental)
    entry = _verified_entry(task, result, baseline.proof_gate_candidates,
                            model.identity)
    verify_knowledge_entry(task, entry)

    store["verified"][task.semantic_id] = entry
    store["experimental"].pop(task.semantic_id, None)
    for attempt in result.attempts:
        if attempt["outcome"] != "verified":
            store["rejected"].append({
                "task_id": task.task_id,
                "semantic_id": task.semantic_id,
                **deepcopy(attempt),
            })
    store["rejected"] = store["rejected"][-2048:]
    store["events"].append({
        "event": "verified-promotion",
        "task_id": task.task_id,
        "semantic_id": task.semantic_id,
        "candidate_id": content_digest(result.candidate.as_json()),
        "selection_model_digest": model.identity,
        "learned_model_digest": result.model.identity,
        "proof_gate_candidates": result.proof_gate_candidates,
        "counterexamples": list(result.counterexamples),
        "reward": task.source_cost - result.proof["after_instructions"],
    })
    store["events"] = store["events"][-4096:]
    store["metrics"]["counterexamples"] += len(result.counterexamples)
    store["metrics"]["proof_gate_candidates"] += \
        result.proof_gate_candidates
    checkpoint = store["model"]["checkpoint_generation"]
    store["model"] = result.model.as_store(checkpoint)
    return store, result


def bad_experimental_graph(task: LinkTask) -> Graph:
    """A deterministic wrong proposal used to prove correction behavior."""
    if len(task.inputs) >= 2:
        nodes = [["INPUT", task.inputs[0]], ["INPUT", task.inputs[1]],
                 ["IOR", 0, 1]]
        output = 2
    else:
        # Keep this helper total for direct/library callers even though the
        # v1 CLI admits only the qualified three-input source block.
        constant = "ones" if task.source_truth == 0 else "zero"
        nodes = [["CONST", constant]]
        output = 0
    raw = {"format": GRAPH_FORMAT, "inputs": list(task.inputs),
           "nodes": nodes, "output": output}
    return parse_graph(raw)


def benchmark_held_out(model: PolicyModel | None = None) -> dict:
    if model is None:
        model = train_policy()
    baseline_model = untrained_policy()
    cases = []
    baseline_total = 0
    trained_total = 0
    for input_count, semantic_truth in held_out_semantics():
        if input_count != 3:
            continue
        inputs = _INPUT_NAMES[:input_count]
        baseline = _search(semantic_truth, inputs, MAX_TREE_OPERATIONS + 1,
                           baseline_model)
        trained = _search(semantic_truth, inputs, MAX_TREE_OPERATIONS + 1,
                          model)
        baseline_total += baseline.proof_gate_candidates
        trained_total += trained.proof_gate_candidates
        cases.append({
            "input_count": input_count,
            "truth_table": semantic_truth,
            "untrained_proof_gate_candidates":
                baseline.proof_gate_candidates,
            "trained_proof_gate_candidates": trained.proof_gate_candidates,
            "target_instructions": trained.proof["after_instructions"],
        })
    return {
        "format": "skrillex.neural-benchmark.v1",
        "held_out_digest": model.held_out_digest,
        "model_digest": model.identity,
        "untrained_proof_gate_candidates": baseline_total,
        "trained_proof_gate_candidates": trained_total,
        "cases": cases,
    }


def canonical_task_bytes(task: LinkTask) -> bytes:
    return canonical_bytes(task.semantic_payload())
