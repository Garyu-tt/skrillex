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
import os
from pathlib import Path
import re
import stat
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
from .source import (
    SOURCE_ADAPTER,
    SOURCE_PROJECTOR,
    SOURCE_USIR_CONTRACT,
    certify_x64_source,
    source_certificate_id,
)


TASK_FORMAT = "skrillex.neural-link-task.v2"
FEATURE_SCHEMA = "skrillex.contextual-bitwise-features.v1"
TRAINER = "skrillex.averaged-pairwise-perceptron.v1"
USIR_SEMANTICS = SOURCE_USIR_CONTRACT
VERIFIER = "skrillex.exhaustive-bitwise-verifier.v1"
GENERATOR = "skrillex.bitwise-enumerator.depth3.v1"
EMITTER_ABI = "skrillex.usir-aarch64-machine.v1"
SEMANTIC_CLASS_FORMAT = "skrillex.neural-semantic-class.v1"
TRANSLATION_RULE_FORMAT = "skrillex.neural-translation-rule.v1"
FEATURE_COUNT = 9
MODEL_EPOCHS = 30
NEGATIVE_SAMPLE_COUNT = 12
EQUIVALENT_SAMPLE_COUNT = 4
ZERO_DIGEST = "0" * 64

_TASK_ID = re.compile(r"[a-z0-9][a-z0-9_.-]{0,95}")
_HEX_BYTES = re.compile(r"(?:[0-9a-f]{2})+")
_HEX_DIGEST = re.compile(r"[0-9a-f]{64}")
_INPUT_NAMES = ("x", "y", "z")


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
    "source_adapter": _contract(SOURCE_ADAPTER, {
        "architecture": "amd64", "mode": "long-flat",
        "entrypoint": "skr_x64_lift_block",
        "admission": "exact-input-end-and-full-consumption",
    }),
    "source_projector": _contract(SOURCE_PROJECTOR, {
        "operations": ["copy", "zero", "ones", "IAND", "IOR", "IXOR"],
        "dependency_analysis": "effect-aware-SSA-v1",
        "max_inputs": 3, "max_nodes": 64,
        "effects": "one-register-x86-logical-flags-sequential-v1",
    }),
    "usir_semantics": _contract(USIR_SEMANTICS, {
        "schema": "include/skrillex/usir.h",
        "observables": ["registers", "flags", "defined_flags", "next_pc"],
    }),
    "target_adapter": _contract("skrillex.target-adapter.aarch64-usir.v1", {
        "operations": ["IAND", "IOR", "IXOR"],
        "machine": "UsirMachine",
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
class LinkTaskRequest:
    task_id: str
    x86_bytes: bytes
    guest_pc: int


@dataclass(frozen=True)
class LinkTask:
    task_id: str
    x86_bytes: bytes
    guest_pc: int
    certificate: dict

    @property
    def certificate_payload(self) -> dict:
        return self.certificate["certificate"]

    @property
    def source(self) -> Graph:
        return parse_graph(self.certificate_payload["graph"])

    @property
    def inputs(self) -> tuple[str, ...]:
        return self.source.inputs

    @property
    def source_truth(self) -> int:
        return self.certificate_payload["truth_table"]

    @property
    def input_registers(self) -> tuple[int, ...]:
        return tuple(self.certificate_payload["input_registers"])

    @property
    def output_register(self) -> int:
        return self.certificate_payload["output_register"]

    @property
    def width(self) -> int:
        return self.certificate_payload["width"]

    @property
    def flag_policy(self) -> str:
        return self.certificate_payload["flag_policy"]

    @property
    def next_pc(self) -> int:
        return self.certificate_payload["next_pc"]

    @property
    def source_cost(self) -> int:
        return self.certificate_payload["direct_cost"]

    def semantic_payload(self) -> dict:
        return {
            "format": TASK_FORMAT,
            "task_id": self.task_id,
            "source": {
                "architecture": "amd64",
                "mode": "long-flat",
                "x86_bytes": self.x86_bytes.hex(),
                "guest_pc": self.guest_pc,
            },
            "certificate": deepcopy(self.certificate),
        }

    @property
    def source_digest(self) -> str:
        return self.source_certificate_id

    @property
    def source_certificate_id(self) -> str:
        return source_certificate_id(self.certificate, self.x86_bytes)

    @property
    def semantic_class_id(self) -> str:
        return content_digest({
            "format": SEMANTIC_CLASS_FORMAT,
            "verifier_class": "lane-independent-bitwise-v1",
            "input_count": len(self.inputs),
            "truth_table": self.source_truth,
            "width": self.width,
            "observable_effects": {
                "register_writes": "one-full-register",
                "flag_policy": self.flag_policy,
                "read_flags": [],
                "written_flags": ["CF", "OF", "PF", "SF", "ZF"],
                "undefined_flags": ["AF"],
                "memory": "none",
                "control": "fallthrough",
                "exceptions": "none",
            },
        })

    @property
    def translation_rule_id(self) -> str:
        authority = {
            key: CONTRACTS[key] for key in (
                "graph_schema", "verifier", "target_cost",
                "target_adapter", "emitter_abi",
            )
        }
        return content_digest({
            "format": TRANSLATION_RULE_FORMAT,
            "semantic_class_id": self.semantic_class_id,
            "contracts": authority,
        })

    @property
    def semantic_id(self) -> str:
        """Compatibility alias for callers not yet renamed to rule identity."""
        return self.translation_rule_id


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
    semantic_reuse: bool = False


def _task_object(raw: object) -> dict:
    expected = {"format", "task_id", "source"}
    if type(raw) is not dict or set(raw) != expected:
        raise LinkerError("link task has unknown or missing fields")
    return raw


def parse_task_request(raw: object) -> LinkTaskRequest:
    data = _task_object(raw)
    if data["format"] != TASK_FORMAT:
        raise LinkerError("unknown link task format")
    task_id = data["task_id"]
    if not isinstance(task_id, str) or not _TASK_ID.fullmatch(task_id):
        raise LinkerError("invalid task identifier")
    source_request = data["source"]
    expected_source = {"architecture", "mode", "x86_bytes", "guest_pc"}
    if type(source_request) is not dict or set(source_request) != expected_source:
        raise LinkerError("link task source request has unknown or missing fields")
    if (source_request["architecture"] != "amd64" or
            source_request["mode"] != "long-flat"):
        raise LinkerError("link task requires the amd64 long-flat source adapter")
    encoded = source_request["x86_bytes"]
    if (not isinstance(encoded, str) or not 2 <= len(encoded) <= 1920 or
            not _HEX_BYTES.fullmatch(encoded)):
        raise LinkerError("task x86 bytes must be bounded lowercase hexadecimal")
    x86_bytes = bytes.fromhex(encoded)
    guest_pc = source_request["guest_pc"]
    if (type(guest_pc) is not int or
            not 0 <= guest_pc <= (1 << 64) - 1 - len(x86_bytes)):
        raise LinkerError("task guest PC is outside the 64-bit address space")
    return LinkTaskRequest(task_id, x86_bytes, guest_pc)


def parse_task(raw: object, *, certifier: str | Path) -> LinkTask:
    request = parse_task_request(raw)
    try:
        certificate = certify_x64_source(
            request.x86_bytes, request.guest_pc, certifier)
    except ValueError as error:
        raise LinkerError(str(error)) from error
    return LinkTask(request.task_id, request.x86_bytes, request.guest_pc,
                    deepcopy(certificate))


def _unique_pairs(pairs: list[tuple[str, object]]) -> dict:
    result = {}
    for key, value in pairs:
        if key in result:
            raise LinkerError(f"duplicate JSON key {key}")
        result[key] = value
    return result


def _reject_constant(value: str) -> None:
    raise LinkerError(f"invalid JSON constant {value}")


def load_task_request(path: str | Path) -> LinkTaskRequest:
    source = Path(path)
    try:
        if not stat.S_ISREG(source.stat().st_mode):
            raise LinkerError("link task must be a regular file")
        flags = os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0)
        descriptor = os.open(source, flags)
        try:
            if not stat.S_ISREG(os.fstat(descriptor).st_mode):
                raise LinkerError("link task must be a regular file")
            with os.fdopen(descriptor, "rb", closefd=False) as stream:
                data = stream.read(64 * 1024 + 1)
        finally:
            os.close(descriptor)
    except OSError as error:
        raise LinkerError(f"cannot read link task: {error}") from error
    if len(data) > 64 * 1024:
        raise LinkerError("link task exceeds the size limit")
    try:
        raw = json.loads(data.decode("utf-8"), object_pairs_hook=_unique_pairs,
                         parse_constant=_reject_constant)
    except (UnicodeError, json.JSONDecodeError, RecursionError) as error:
        raise LinkerError(f"invalid link task JSON: {error}") from error
    return parse_task_request(raw)


def load_task(path: str | Path, *, certifier: str | Path) -> LinkTask:
    request = load_task_request(path)
    try:
        certificate = certify_x64_source(
            request.x86_bytes, request.guest_pc, certifier)
    except ValueError as error:
        raise LinkerError(str(error)) from error
    return LinkTask(request.task_id, request.x86_bytes, request.guest_pc,
                    deepcopy(certificate))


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


def _authority_contract_digest() -> str:
    return content_digest({key: CONTRACTS[key] for key in (
        "graph_schema", "verifier", "target_cost", "target_adapter",
        "emitter_abi",
    )})


def _rule_proof(task: LinkTask, candidate: Graph) -> dict:
    record = make_record(task.source, candidate)["proof"]
    return {
        "truth_table": record["truth_table"],
        "rows": record["rows"],
        "target_instructions": record["after_instructions"],
        "verifier_class": "lane-independent-bitwise-v1",
    }


def verify_translation_rule(task: LinkTask, entry: object) -> Graph:
    expected = {
        "state", "translation_rule_id", "semantic_class_id", "candidate_id",
        "candidate", "proof", "authority_contract_digest",
        "selection_model_digest", "learned_model_digest",
        "proof_gate_candidates", "counterexamples", "performance",
    }
    if type(entry) is not dict or set(entry) != expected:
        raise LinkerError("verified rule has unknown or missing fields")
    if (entry["state"] != "verified" or
            entry["translation_rule_id"] != task.translation_rule_id or
            entry["semantic_class_id"] != task.semantic_class_id or
            entry["authority_contract_digest"] != _authority_contract_digest()):
        raise LinkerError("verified rule is stale for this semantic class")
    if (not isinstance(entry["selection_model_digest"], str) or
            not _HEX_DIGEST.fullmatch(entry["selection_model_digest"]) or
            not isinstance(entry["learned_model_digest"], str) or
            not _HEX_DIGEST.fullmatch(entry["learned_model_digest"])):
        raise LinkerError("verified rule model provenance is invalid")
    candidate = _entry_graph(entry)
    if (candidate.inputs != task.inputs or
            content_digest(candidate.as_json()) != entry["candidate_id"]):
        raise LinkerError("verified rule candidate identity mismatch")
    proof = _rule_proof(task, candidate)
    if proof != entry["proof"]:
        raise LinkerError("verified rule proof does not recompute")
    if proof["target_instructions"] >= task.source_cost:
        raise LinkerError("verified rule is not an improvement for this source")
    count = entry["proof_gate_candidates"]
    counterexamples = entry["counterexamples"]
    performance = entry["performance"]
    expected_performance_fields = {
        "untrained_proof_gate_candidates", "trained_proof_gate_candidates",
        "first_verified_candidate", "origin_source_instructions",
        "target_instructions",
    }
    rows = 1 << len(task.inputs)
    if (type(count) is not int or count <= 0 or
            type(counterexamples) is not list or
            any(type(row) is not int or not 0 <= row < rows
                for row in counterexamples) or
            len(counterexamples) != len(set(counterexamples)) or
            len(counterexamples) > count):
        raise LinkerError("verified rule proof-gate history is invalid")
    if (type(performance) is not dict or
            set(performance) != expected_performance_fields or
            any(type(value) is not int or value < 0
                for value in performance.values()) or
            performance["trained_proof_gate_candidates"] != count or
            not 1 <= performance["first_verified_candidate"] <= count or
            performance["untrained_proof_gate_candidates"] <= 0 or
            performance["origin_source_instructions"] <= 0 or
            performance["target_instructions"] !=
            proof["target_instructions"]):
        raise LinkerError("verified rule performance evidence is invalid")
    return candidate


def source_binding(task: LinkTask) -> dict:
    """Return one exact certificate-to-rule binding, separate from authority."""
    payload = task.certificate_payload
    return {
        "state": "bound",
        "source_certificate_id": task.source_certificate_id,
        "semantic_class_id": task.semantic_class_id,
        "translation_rule_id": task.translation_rule_id,
        "certificate": deepcopy(task.certificate),
        "constraints": {
            "width": task.width,
            "flag_policy": task.flag_policy,
            "input_registers": list(task.input_registers),
            "output_register": task.output_register,
            "next_pc": task.next_pc,
            "source_instructions": payload["source_instruction_count"],
            "source_direct_cost": task.source_cost,
        },
    }


def verify_source_binding(task: LinkTask, binding: object,
                          rule: object) -> Graph:
    if binding != source_binding(task):
        raise LinkerError("source binding does not match the fresh certificate")
    return verify_translation_rule(task, rule)


def verify_knowledge_entry(task: LinkTask, entry: object) -> Graph:
    """Compatibility wrapper for callers validating a reusable rule."""
    return verify_translation_rule(task, entry)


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
        "rules": {},
        "source_bindings": {},
        "rejected": [],
        "metrics": {
            "cache_hits": 0,
            "semantic_reuses": 0,
            "source_bindings": 0,
            "counterexamples": 0,
            "training_runs": int(model.epochs > 0),
            "proof_gate_candidates": 0,
        },
        "events": [],
    }


def _verified_rule(task: LinkTask, result: SearchResult,
                   baseline_candidates: int,
                   selection_model_digest: str) -> dict:
    candidate_id = content_digest(result.candidate.as_json())
    return {
        "state": "verified",
        "translation_rule_id": task.translation_rule_id,
        "semantic_class_id": task.semantic_class_id,
        "candidate_id": candidate_id,
        "candidate": result.candidate.as_json(),
        "proof": _rule_proof(task, result.candidate),
        "authority_contract_digest": _authority_contract_digest(),
        "selection_model_digest": selection_model_digest,
        "learned_model_digest": result.model.identity,
        "proof_gate_candidates": result.proof_gate_candidates,
        "counterexamples": list(result.counterexamples),
        "performance": {
            "untrained_proof_gate_candidates": baseline_candidates,
            "trained_proof_gate_candidates": result.proof_gate_candidates,
            "first_verified_candidate": result.first_verified_candidate,
            "origin_source_instructions":
                task.certificate_payload["source_instruction_count"],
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
    rules = store.get("rules")
    bindings = store.get("source_bindings")
    if type(rules) is not dict or type(bindings) is not dict:
        raise LinkerError("knowledge rule or source-binding section is invalid")
    existing = rules.get(task.translation_rule_id)
    model = PolicyModel.from_store(store.get("model"))
    if existing is not None:
        candidate = verify_translation_rule(task, existing)
        binding = bindings.get(task.source_certificate_id)
        semantic_reuse = binding is None
        if binding is None:
            bindings[task.source_certificate_id] = source_binding(task)
            store["metrics"]["semantic_reuses"] += 1
            store["metrics"]["source_bindings"] += 1
        else:
            verify_source_binding(task, binding, existing)
        store["metrics"]["cache_hits"] += 1
        result = SearchResult(
            candidate, make_record(task.source, candidate)["proof"], 0, (), (),
            model, 0, True, semantic_reuse,
        )
        return store, result

    experimental = seed_experimental
    stored_experiment = store.get("experimental", {}).get(
        task.translation_rule_id)
    if stored_experiment is not None:
        if (type(stored_experiment) is not dict or
                set(stored_experiment) != {
                    "state", "semantic_class_id", "candidate"} or
                stored_experiment["state"] != "experimental" or
                stored_experiment["semantic_class_id"] !=
                task.semantic_class_id):
            raise LinkerError("stored experimental entry is malformed")
        experimental = _entry_graph(stored_experiment)

    baseline = synthesize_task(task, untrained_policy())
    result = synthesize_task(task, model, experimental)
    entry = _verified_rule(task, result, baseline.proof_gate_candidates,
                           model.identity)
    verify_translation_rule(task, entry)

    store["rules"][task.translation_rule_id] = entry
    store["source_bindings"][task.source_certificate_id] = source_binding(task)
    store["metrics"]["source_bindings"] += 1
    store["experimental"].pop(task.translation_rule_id, None)
    for attempt in result.attempts:
        if attempt["outcome"] != "verified":
            store["rejected"].append({
                "task_id": task.task_id,
                "semantic_class_id": task.semantic_class_id,
                "translation_rule_id": task.translation_rule_id,
                **deepcopy(attempt),
            })
    store["rejected"] = store["rejected"][-2048:]
    store["events"].append({
        "event": "verified-promotion",
        "task_id": task.task_id,
        "source_certificate_id": task.source_certificate_id,
        "semantic_class_id": task.semantic_class_id,
        "translation_rule_id": task.translation_rule_id,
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
        # Keep this helper total for direct/library callers even when a source
        # certificate discovers only one live input.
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
