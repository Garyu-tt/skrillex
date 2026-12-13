#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fail-closed persistent knowledge for the bounded Neural Linker.

The model may rank synthesis candidates, but this module deliberately grants
it no execution authority.  It only provides a bounded, canonical checkpoint
chain whose consumers must independently re-run their semantic verifier.
"""

from __future__ import annotations

from contextlib import contextmanager
from copy import deepcopy
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import re
from tempfile import NamedTemporaryFile
import time
from typing import Any


STORE_FORMAT = "skrillex.neural-knowledge.v2"
MAX_STORE_BYTES = 1024 * 1024

_ZERO_DIGEST = "0" * 64
_HEX_DIGEST = re.compile(r"[0-9a-f]{64}")
_NAME = re.compile(r"[A-Za-z][A-Za-z0-9_.:-]{0,127}")
_TOP_LEVEL = {
    "format", "generation", "parent_digest", "contracts", "model",
    "experimental", "rules", "source_bindings", "rejected", "metrics",
    "events", "integrity",
}
_MODEL_FIELDS = {
    "weights", "epochs", "pairs_seen", "updates", "feature_count",
    "training_digest", "held_out_digest", "checkpoint_generation",
}
_METRIC_FIELDS = {
    "cache_hits", "semantic_reuses", "source_bindings", "counterexamples",
    "training_runs", "proof_gate_candidates",
}
_EXPERIMENTAL_FIELDS = {"state", "semantic_class_id", "candidate"}
_RULE_FIELDS = {
    "state", "translation_rule_id", "semantic_class_id", "candidate_id",
    "candidate", "proof", "authority_contract_digest",
    "selection_model_digest", "learned_model_digest",
    "proof_gate_candidates", "counterexamples", "performance",
}
_SOURCE_BINDING_FIELDS = {
    "state", "source_certificate_id", "semantic_class_id",
    "translation_rule_id", "certificate", "constraints",
}
_PROOF_FIELDS = {
    "truth_table", "rows", "target_instructions", "verifier_class",
}
_CONSTRAINT_FIELDS = {
    "width", "flag_policy", "input_registers", "output_register", "next_pc",
    "source_instructions", "source_direct_cost",
}
_PERFORMANCE_FIELDS = {
    "untrained_proof_gate_candidates", "trained_proof_gate_candidates",
    "first_verified_candidate", "origin_source_instructions",
    "target_instructions",
}
_REJECTED_BASE_FIELDS = {
    "task_id", "semantic_class_id", "translation_rule_id", "candidate_id",
    "cost", "score", "outcome",
}
_EVENT_FIELDS = {
    "event", "task_id", "source_certificate_id", "semantic_class_id",
    "translation_rule_id", "candidate_id",
    "proof_gate_candidates", "counterexamples", "reward",
    "selection_model_digest", "learned_model_digest",
}
_GRAPH_FIELDS = {"format", "inputs", "nodes", "output"}
_CERTIFICATE_ENVELOPE_FIELDS = {"format", "status", "certificate"}
_CERTIFICATE_FIELDS = {
    "abi_version", "source_byte_count", "source_sha256", "usir_sha256", "guest_pc",
    "next_pc", "truth_table", "direct_cost", "source_instruction_count",
    "usir_instruction_count", "input_count", "input_registers",
    "output_register", "width", "flag_policy", "effects", "graph",
}
_EFFECT_FIELDS = {
    "register_dependencies", "register_writes", "flag_dependencies",
    "flag_writes", "flag_undefined",
}

_MAX_CONTRACTS = 64
_MAX_MODEL_FEATURES = 128
_MAX_ENTRIES = 512
_MAX_REJECTED = 2048
_MAX_EVENTS = 4096
_MAX_JSON_DEPTH = 12
_MAX_CONTAINER_ITEMS = 4096
_MAX_STRING_BYTES = 8192
_MAX_INTEGER = (1 << 64) - 1
_MAX_WEIGHT = 1_000_000_000
_LOCK_TIMEOUT_SECONDS = 10.0
_LOCK_POLL_SECONDS = 0.01


class KnowledgeError(ValueError):
    """A knowledge file is malformed, corrupt, or cannot be committed."""


class StaleKnowledgeError(KnowledgeError):
    """Stored contracts do not match the contracts requested by the caller."""


def _utf8_size(value: str, context: str) -> int:
    try:
        return len(value.encode("utf-8"))
    except UnicodeError as error:
        raise KnowledgeError(f"{context} is not valid UTF-8 text") from error


def _plain_dict(value: object, context: str) -> dict[str, Any]:
    if type(value) is not dict:
        raise KnowledgeError(f"{context} must be an object")
    return value


def _bounded_integer(value: object, context: str, *, nonnegative: bool = False) -> int:
    if type(value) is not int:
        raise KnowledgeError(f"{context} must be an integer")
    lower = 0 if nonnegative else -_MAX_INTEGER
    if not lower <= value <= _MAX_INTEGER:
        raise KnowledgeError(f"{context} is outside the supported range")
    return value


def _digest(value: object, context: str, *, allow_zero: bool = False) -> str:
    if (not isinstance(value, str) or not _HEX_DIGEST.fullmatch(value) or
            (not allow_zero and value == _ZERO_DIGEST)):
        raise KnowledgeError(f"{context} must be a lowercase SHA-256 digest")
    return value


def _bounded_json(value: object, context: str, depth: int = 0) -> None:
    if depth > _MAX_JSON_DEPTH:
        raise KnowledgeError(f"{context} exceeds the nesting limit")
    if value is None or type(value) is bool:
        return
    if type(value) is int:
        _bounded_integer(value, context)
        return
    if type(value) is float:
        if not math.isfinite(value):
            raise KnowledgeError(f"{context} contains a non-finite number")
        return
    if isinstance(value, str):
        if _utf8_size(value, context) > _MAX_STRING_BYTES:
            raise KnowledgeError(f"{context} contains an oversized string")
        return
    if type(value) is list:
        if len(value) > _MAX_CONTAINER_ITEMS:
            raise KnowledgeError(f"{context} contains too many items")
        for index, item in enumerate(value):
            _bounded_json(item, f"{context}[{index}]", depth + 1)
        return
    if type(value) is dict:
        if len(value) > _MAX_CONTAINER_ITEMS:
            raise KnowledgeError(f"{context} contains too many fields")
        for key, item in value.items():
            if not isinstance(key, str) or not key:
                raise KnowledgeError(f"{context} keys must be nonempty strings")
            if _utf8_size(key, f"{context} key") > 256:
                raise KnowledgeError(f"{context} contains an oversized key")
            _bounded_json(item, f"{context}.{key}", depth + 1)
        return
    raise KnowledgeError(f"{context} contains a non-JSON value")


def _exact_object(value: object, context: str,
                  fields: set[str]) -> dict[str, Any]:
    result = _plain_dict(value, context)
    if set(result) != fields:
        raise KnowledgeError(f"{context} has unknown or missing fields")
    return result


def _bounded_text(value: object, context: str, *, maximum: int = 512) -> str:
    if (not isinstance(value, str) or not value or
            _utf8_size(value, context) > maximum):
        raise KnowledgeError(f"{context} must be a bounded nonempty string")
    return value


def _integer_list(value: object, context: str, *, maximum: int) -> list[int]:
    if type(value) is not list or len(value) > maximum:
        raise KnowledgeError(f"{context} must be a bounded integer list")
    for index, item in enumerate(value):
        _bounded_integer(item, f"{context}[{index}]", nonnegative=True)
    return value


def _validate_graph(value: object, context: str) -> dict[str, Any]:
    graph = _exact_object(value, context, _GRAPH_FIELDS)
    _bounded_text(graph["format"], f"{context}.format", maximum=128)
    inputs = graph["inputs"]
    nodes = graph["nodes"]
    if (type(inputs) is not list or not 1 <= len(inputs) <= 3 or
            any(not isinstance(item, str) or not item or
                _utf8_size(item, f"{context}.inputs") > 64 for item in inputs)):
        raise KnowledgeError(f"{context}.inputs must be a bounded name list")
    if type(nodes) is not list or not 1 <= len(nodes) <= 64:
        raise KnowledgeError(f"{context}.nodes must be a bounded list")
    for index, node in enumerate(nodes):
        if type(node) is not list or not 2 <= len(node) <= 3:
            raise KnowledgeError(f"{context}.nodes[{index}] is malformed")
        _bounded_json(node, f"{context}.nodes[{index}]")
    _bounded_integer(graph["output"], f"{context}.output", nonnegative=True)
    return graph


def _validate_proof(value: object, context: str) -> dict[str, int]:
    proof = _exact_object(value, context, _PROOF_FIELDS)
    for field in ("truth_table", "rows", "target_instructions"):
        _bounded_integer(proof[field], f"{context}.{field}", nonnegative=True)
    _bounded_text(proof["verifier_class"], f"{context}.verifier_class",
                  maximum=128)
    return proof


def _validate_constraints(value: object, context: str) -> dict[str, Any]:
    constraints = _exact_object(value, context, _CONSTRAINT_FIELDS)
    for field in ("width", "output_register", "next_pc",
                  "source_instructions", "source_direct_cost"):
        _bounded_integer(constraints[field], f"{context}.{field}",
                         nonnegative=True)
    _bounded_text(constraints["flag_policy"], f"{context}.flag_policy",
                  maximum=128)
    _integer_list(constraints["input_registers"],
                  f"{context}.input_registers", maximum=3)
    return constraints


def _validate_performance(value: object, context: str) -> dict[str, int]:
    performance = _exact_object(value, context, _PERFORMANCE_FIELDS)
    for field in _PERFORMANCE_FIELDS:
        _bounded_integer(performance[field], f"{context}.{field}",
                         nonnegative=True)
    return performance


def _validate_certificate(value: object, context: str) -> dict[str, Any]:
    envelope = _exact_object(value, context, _CERTIFICATE_ENVELOPE_FIELDS)
    if (envelope["format"] != "skrillex.x64-neural-source-certificate.v1" or
            envelope["status"] != "certified"):
        raise KnowledgeError(f"{context} identity is invalid")
    certificate = _exact_object(envelope["certificate"],
                                f"{context}.certificate",
                                _CERTIFICATE_FIELDS)
    if certificate["abi_version"] != 1 or certificate["width"] != 64:
        raise KnowledgeError(f"{context} ABI or width is unsupported")
    for field in ("source_byte_count", "guest_pc", "next_pc", "truth_table",
                  "direct_cost", "source_instruction_count",
                  "usir_instruction_count", "input_count", "output_register"):
        _bounded_integer(certificate[field], f"{context}.{field}",
                         nonnegative=True)
    _digest(certificate["source_sha256"], f"{context}.source_sha256")
    _digest(certificate["usir_sha256"], f"{context}.usir_sha256")
    _bounded_text(certificate["flag_policy"], f"{context}.flag_policy",
                  maximum=128)
    registers = _integer_list(certificate["input_registers"],
                              f"{context}.input_registers", maximum=3)
    if len(registers) != certificate["input_count"]:
        raise KnowledgeError(f"{context} input count is inconsistent")
    effects = _exact_object(certificate["effects"], f"{context}.effects",
                            _EFFECT_FIELDS)
    for field, width in (("register_dependencies", 8),
                         ("register_writes", 8),
                         ("flag_dependencies", 4),
                         ("flag_writes", 4),
                         ("flag_undefined", 4)):
        value = effects[field]
        if (not isinstance(value, str) or len(value) != width or
                any(character not in "0123456789abcdef" for character in value)):
            raise KnowledgeError(f"{context}.effects.{field} is invalid")
    _validate_graph(certificate["graph"], f"{context}.graph")
    return envelope


def _validate_source_binding(value: object, context: str) -> dict[str, Any]:
    binding = _exact_object(value, context, _SOURCE_BINDING_FIELDS)
    if binding["state"] != "bound":
        raise KnowledgeError(f"{context}.state is invalid")
    for field in ("source_certificate_id", "semantic_class_id",
                  "translation_rule_id"):
        _digest(binding[field], f"{context}.{field}")
    _validate_certificate(binding["certificate"], f"{context}.certificate")
    _validate_constraints(binding["constraints"], f"{context}.constraints")
    return binding


def canonical_bytes(value: object) -> bytes:
    """Return the one canonical UTF-8 representation used for all digests."""
    _bounded_json(value, "value")
    try:
        return json.dumps(value, ensure_ascii=False, allow_nan=False,
                          sort_keys=True, separators=(",", ":")).encode("utf-8")
    except (TypeError, ValueError, UnicodeError) as error:
        raise KnowledgeError(f"value cannot be serialized canonically: {error}") from error


def content_digest(value: object) -> str:
    """Hash canonical content, independent of insertion order or whitespace."""
    return sha256(canonical_bytes(value)).hexdigest()


def _validate_contracts(value: object) -> dict[str, str]:
    contracts = _plain_dict(value, "contracts")
    if not contracts or len(contracts) > _MAX_CONTRACTS:
        raise KnowledgeError("contracts must contain a bounded nonempty mapping")
    for key, contract in contracts.items():
        if not isinstance(key, str) or not _NAME.fullmatch(key):
            raise KnowledgeError("contract names must use the stable identifier alphabet")
        if (not isinstance(contract, str) or not contract or
                _utf8_size(contract, f"contract {key}") > 512):
            raise KnowledgeError(f"contract {key} must be a bounded nonempty string")
    return contracts


def _validate_model(value: object) -> dict[str, Any]:
    model = _plain_dict(value, "model")
    if set(model) != _MODEL_FIELDS:
        raise KnowledgeError("model has unknown or missing fields")
    weights = model["weights"]
    if (type(weights) is not list or not 1 <= len(weights) <= _MAX_MODEL_FEATURES or
            any(type(weight) is not int or abs(weight) > _MAX_WEIGHT
                for weight in weights)):
        raise KnowledgeError("model weights must be a bounded integer vector")
    feature_count = _bounded_integer(model["feature_count"], "model.feature_count",
                                     nonnegative=True)
    if feature_count != len(weights):
        raise KnowledgeError("model feature_count does not match its weight vector")
    for field in ("epochs", "pairs_seen", "updates", "checkpoint_generation"):
        _bounded_integer(model[field], f"model.{field}", nonnegative=True)
    _digest(model["training_digest"], "model.training_digest", allow_zero=True)
    _digest(model["held_out_digest"], "model.held_out_digest", allow_zero=True)
    return model


def _entry_mapping(value: object, context: str) -> dict[str, dict[str, Any]]:
    entries = _plain_dict(value, context)
    if len(entries) > _MAX_ENTRIES:
        raise KnowledgeError(f"{context} contains too many entries")
    return entries


def _validate_experimental(value: object) -> dict[str, dict[str, Any]]:
    entries = _entry_mapping(value, "experimental")
    for rule_id, raw in entries.items():
        _digest(rule_id, "experimental entry id")
        entry = _exact_object(raw, f"experimental.{rule_id}",
                              _EXPERIMENTAL_FIELDS)
        if entry["state"] != "experimental":
            raise KnowledgeError(f"experimental.{rule_id}.state is invalid")
        _digest(entry["semantic_class_id"],
                f"experimental.{rule_id}.semantic_class_id")
        _validate_graph(entry["candidate"],
                        f"experimental.{rule_id}.candidate")
    return entries


def _validate_rules(value: object) -> dict[str, dict[str, Any]]:
    entries = _entry_mapping(value, "rules")
    for rule_id, raw in entries.items():
        _digest(rule_id, "rule entry id")
        context = f"rules.{rule_id}"
        entry = _exact_object(raw, context, _RULE_FIELDS)
        if entry["state"] != "verified":
            raise KnowledgeError(f"{context}.state is invalid")
        if (_digest(entry["translation_rule_id"],
                    f"{context}.translation_rule_id") != rule_id):
            raise KnowledgeError(f"{context}.translation_rule_id does not match key")
        _digest(entry["semantic_class_id"], f"{context}.semantic_class_id")
        _digest(entry["candidate_id"], f"{context}.candidate_id")
        _validate_graph(entry["candidate"], f"{context}.candidate")
        proof = _validate_proof(entry["proof"], f"{context}.proof")
        _digest(entry["authority_contract_digest"],
                f"{context}.authority_contract_digest")
        _digest(entry["selection_model_digest"],
                f"{context}.selection_model_digest")
        _digest(entry["learned_model_digest"],
                f"{context}.learned_model_digest")
        inspected = _bounded_integer(entry["proof_gate_candidates"],
                                     f"{context}.proof_gate_candidates",
                                     nonnegative=True)
        _integer_list(entry["counterexamples"], f"{context}.counterexamples",
                      maximum=8)
        performance = _validate_performance(entry["performance"],
                                            f"{context}.performance")
        if performance["trained_proof_gate_candidates"] != inspected:
            raise KnowledgeError(f"{context}.performance disagrees with entry")
        if (performance["first_verified_candidate"] > inspected or
                performance["target_instructions"] !=
                proof["target_instructions"]):
            raise KnowledgeError(f"{context}.performance disagrees with proof")
    return entries


def _validate_source_bindings(value: object) -> dict[str, dict[str, Any]]:
    entries = _entry_mapping(value, "source_bindings")
    for source_id, raw in entries.items():
        _digest(source_id, "source binding id")
        context = f"source_bindings.{source_id}"
        binding = _validate_source_binding(raw, context)
        if binding["source_certificate_id"] != source_id:
            raise KnowledgeError(f"{context} id does not match its key")
    return entries


def _validate_rejected(value: object) -> list[dict[str, Any]]:
    if type(value) is not list or len(value) > _MAX_REJECTED:
        raise KnowledgeError("rejected must be a bounded list")
    for index, raw in enumerate(value):
        context = f"rejected[{index}]"
        if type(raw) is not dict:
            raise KnowledgeError(f"{context} must be an object")
        outcome = raw.get("outcome")
        fields = set(_REJECTED_BASE_FIELDS)
        if outcome == "counterexample":
            fields.add("counterexample")
        elif outcome != "equivalent-not-improving":
            raise KnowledgeError(f"{context}.outcome is invalid")
        entry = _exact_object(raw, context, fields)
        _bounded_text(entry["task_id"], f"{context}.task_id", maximum=256)
        _digest(entry["semantic_class_id"], f"{context}.semantic_class_id")
        _digest(entry["translation_rule_id"], f"{context}.translation_rule_id")
        _digest(entry["candidate_id"], f"{context}.candidate_id")
        _bounded_integer(entry["cost"], f"{context}.cost", nonnegative=True)
        _bounded_integer(entry["score"], f"{context}.score")
        if outcome == "counterexample":
            _bounded_integer(entry["counterexample"],
                             f"{context}.counterexample", nonnegative=True)
    return value


def _validate_events(value: object) -> list[dict[str, Any]]:
    if type(value) is not list or len(value) > _MAX_EVENTS:
        raise KnowledgeError("events must be a bounded list")
    for index, raw in enumerate(value):
        context = f"events[{index}]"
        event = _exact_object(raw, context, _EVENT_FIELDS)
        if event["event"] != "verified-promotion":
            raise KnowledgeError(f"{context}.event is invalid")
        _bounded_text(event["task_id"], f"{context}.task_id", maximum=256)
        _digest(event["source_certificate_id"],
                f"{context}.source_certificate_id")
        _digest(event["semantic_class_id"], f"{context}.semantic_class_id")
        _digest(event["translation_rule_id"],
                f"{context}.translation_rule_id")
        _digest(event["candidate_id"], f"{context}.candidate_id")
        _digest(event["selection_model_digest"],
                f"{context}.selection_model_digest")
        _digest(event["learned_model_digest"],
                f"{context}.learned_model_digest")
        _bounded_integer(event["proof_gate_candidates"],
                         f"{context}.proof_gate_candidates", nonnegative=True)
        _integer_list(event["counterexamples"], f"{context}.counterexamples",
                      maximum=8)
        _bounded_integer(event["reward"], f"{context}.reward", nonnegative=True)
    return value


def _validate_metrics(value: object) -> dict[str, int]:
    metrics = _plain_dict(value, "metrics")
    if set(metrics) != _METRIC_FIELDS:
        raise KnowledgeError("metrics has unknown or missing fields")
    for key, count in metrics.items():
        _bounded_integer(count, f"metrics.{key}", nonnegative=True)
    return metrics


def _validate_payload(payload: object) -> dict[str, Any]:
    data = _plain_dict(payload, "knowledge store")
    expected = _TOP_LEVEL - {"integrity"}
    if set(data) != expected:
        raise KnowledgeError("knowledge store has unknown or missing fields")
    if data["format"] != STORE_FORMAT:
        raise KnowledgeError("unknown knowledge store format")
    _bounded_integer(data["generation"], "generation", nonnegative=True)
    _digest(data["parent_digest"], "parent_digest", allow_zero=True)
    _validate_contracts(data["contracts"])
    model = _validate_model(data["model"])
    if model["checkpoint_generation"] != data["generation"]:
        raise KnowledgeError("model checkpoint_generation does not match generation")
    _validate_experimental(data["experimental"])
    _validate_rules(data["rules"])
    _validate_source_bindings(data["source_bindings"])
    _validate_rejected(data["rejected"])
    _validate_metrics(data["metrics"])
    _validate_events(data["events"])
    _bounded_json(data, "knowledge store")
    return data


def seal_store(payload: object) -> dict[str, Any]:
    """Validate and attach an integrity digest to an unsealed store payload."""
    data = _plain_dict(payload, "knowledge store")
    if "integrity" in data:
        # Never turn a corrupted sealed object into a newly trusted one. The
        # later-defined function is resolved when this API is called.
        return validate_store(data)
    checked = deepcopy(_validate_payload(data))
    checked["integrity"] = content_digest(checked)
    return checked


def validate_store(raw: object,
                   expected_contracts: dict[str, str] | None = None) -> dict[str, Any]:
    """Validate shape, integrity, and optionally the complete contract set."""
    store = _plain_dict(raw, "knowledge store")
    if set(store) != _TOP_LEVEL:
        raise KnowledgeError("knowledge store has unknown or missing fields")
    integrity = _digest(store["integrity"], "integrity")
    payload = {key: value for key, value in store.items() if key != "integrity"}
    _validate_payload(payload)
    if content_digest(payload) != integrity:
        raise KnowledgeError("knowledge store integrity mismatch")
    if expected_contracts is not None:
        expected = _validate_contracts(expected_contracts)
        if payload["contracts"] != expected:
            raise StaleKnowledgeError("knowledge contracts do not match this runtime")
    return deepcopy(store)


def _unique_pairs(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        if key in result:
            raise KnowledgeError(f"duplicate JSON key {key}")
        result[key] = value
    return result


def _reject_constant(value: str) -> None:
    raise KnowledgeError(f"invalid JSON constant {value}")


def read_store(path: str | os.PathLike[str],
               expected_contracts: dict[str, str] | None = None) -> dict[str, Any]:
    """Read one bounded UTF-8 store and validate it before returning content."""
    source = Path(path)
    try:
        with source.open("rb") as stream:
            data = stream.read(MAX_STORE_BYTES + 1)
    except OSError as error:
        raise KnowledgeError(f"cannot read knowledge store: {error}") from error
    if len(data) > MAX_STORE_BYTES:
        raise KnowledgeError("knowledge store exceeds the size limit")
    try:
        raw = json.loads(data.decode("utf-8"), object_pairs_hook=_unique_pairs,
                         parse_constant=_reject_constant)
    except (UnicodeError, json.JSONDecodeError, RecursionError) as error:
        raise KnowledgeError(f"invalid knowledge JSON: {error}") from error
    return validate_store(raw, expected_contracts)


def _store_bytes(store: dict[str, Any]) -> bytes:
    data = canonical_bytes(store) + b"\n"
    if len(data) > MAX_STORE_BYTES:
        raise KnowledgeError("knowledge store exceeds the size limit")
    return data


def _atomic_replace(path: Path, data: bytes) -> None:
    temporary: Path | None = None
    try:
        with NamedTemporaryFile(mode="wb", dir=path.parent, delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
        temporary = None
    except OSError as error:
        raise KnowledgeError(f"cannot commit knowledge checkpoint: {error}") from error
    finally:
        if temporary is not None:
            try:
                temporary.unlink(missing_ok=True)
            except OSError:
                pass


def _fsync_directory(path: Path) -> None:
    flags = os.O_RDONLY | getattr(os, "O_DIRECTORY", 0)
    descriptor: int | None = None
    try:
        descriptor = os.open(path, flags)
        os.fsync(descriptor)
    except OSError:
        # Windows and some filesystems do not permit fsync on directories.
        pass
    finally:
        if descriptor is not None:
            os.close(descriptor)


@contextmanager
def _store_lock(destination: Path):
    """Serialize one complete compare/checkpoint/publish transaction.

    The permanent one-byte sidecar is protected by a kernel advisory lock.
    Closing the descriptor, including process termination, releases ownership,
    so recovery needs no racy stale-file deletion protocol.
    """
    lock_path = destination.with_name(f"{destination.name}.lock")
    descriptor: int | None = None
    try:
        descriptor = os.open(lock_path, os.O_RDWR | os.O_CREAT, 0o600)
        if os.fstat(descriptor).st_size < 1:
            os.lseek(descriptor, 0, os.SEEK_SET)
            os.write(descriptor, b"\0")
            os.fsync(descriptor)
    except OSError as error:
        if descriptor is not None:
            try:
                os.close(descriptor)
            except OSError:
                pass
        raise KnowledgeError(f"cannot open knowledge store lock: {error}") from error

    deadline = time.monotonic() + _LOCK_TIMEOUT_SECONDS
    acquired = False
    while not acquired:
        try:
            if os.name == "nt":
                import msvcrt
                os.lseek(descriptor, 0, os.SEEK_SET)
                msvcrt.locking(descriptor, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
            acquired = True
        except OSError as error:
            if time.monotonic() >= deadline:
                os.close(descriptor)
                raise KnowledgeError(
                    "knowledge store is busy with another writer") from error
            time.sleep(_LOCK_POLL_SECONDS)

    try:
        yield
    finally:
        try:
            try:
                if os.name == "nt":
                    import msvcrt
                    os.lseek(descriptor, 0, os.SEEK_SET)
                    msvcrt.locking(descriptor, msvcrt.LK_UNLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(descriptor, fcntl.LOCK_UN)
            except OSError:
                # Closing the descriptor is the authoritative kernel release.
                # Do not report a completed HEAD publication as failed merely
                # because an explicit unlock diagnostic was unavailable.
                pass
        finally:
            os.close(descriptor)


def _materialize_checkpoint(checkpoint_directory: Path,
                            store: dict[str, Any]) -> bytes:
    encoded = _store_bytes(store)
    checkpoint = checkpoint_directory / f"{store['integrity']}.json"
    if checkpoint.exists():
        try:
            if checkpoint.read_bytes() != encoded:
                raise KnowledgeError("content-addressed checkpoint collision")
        except OSError as error:
            raise KnowledgeError(f"cannot inspect checkpoint: {error}") from error
    else:
        _atomic_replace(checkpoint, encoded)
        _fsync_directory(checkpoint_directory)
    return encoded


def write_store(path: str | os.PathLike[str], payload: object, *,
                expected_parent_digest: str | None = None) -> dict[str, Any]:
    """Compare-and-swap a generation and retain a content-addressed checkpoint.

    Existing stores require the integrity digest observed by the caller.  This
    prevents a stale learner from silently overwriting a newer checkpoint while
    claiming that checkpoint as its parent.
    """
    destination = Path(path)
    try:
        destination.parent.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        raise KnowledgeError(f"cannot create knowledge directory: {error}") from error

    provided = _plain_dict(payload, "knowledge store")
    if "integrity" in provided:
        provided = validate_store(provided)
    base = {key: deepcopy(value) for key, value in provided.items()
            if key != "integrity"}
    _validate_payload(base)

    with _store_lock(destination):
        previous: dict[str, Any] | None = None
        if destination.exists():
            previous = read_store(destination)
            if expected_parent_digest is None:
                raise KnowledgeError(
                    "existing knowledge store requires expected parent digest")
            expected = _digest(expected_parent_digest,
                               "expected parent digest")
            if expected != previous["integrity"]:
                raise KnowledgeError("knowledge store changed since it was read")
            if base["generation"] != previous["generation"]:
                raise KnowledgeError(
                    "knowledge payload is based on a stale generation")
            generation = previous["generation"] + 1
            if generation > _MAX_INTEGER:
                raise KnowledgeError("knowledge generation overflow")
            parent_digest = previous["integrity"]
        else:
            if expected_parent_digest not in (None, _ZERO_DIGEST):
                raise KnowledgeError(
                    "new knowledge store cannot have an existing parent")
            if (base["generation"] != 0 or
                    base["parent_digest"] != _ZERO_DIGEST):
                raise KnowledgeError(
                    "new knowledge store must start at generation zero")
            generation = 1
            parent_digest = _ZERO_DIGEST
        base["generation"] = generation
        base["parent_digest"] = parent_digest
        base["model"]["checkpoint_generation"] = generation
        sealed = seal_store(base)

        checkpoint_directory = (
            destination.parent / f"{destination.name}.checkpoints")
        try:
            checkpoint_directory.mkdir(parents=True, exist_ok=True)
        except OSError as error:
            raise KnowledgeError(
                f"cannot create checkpoint directory: {error}") from error

        # A fresh clone contains the committed HEAD but not the ignored local
        # checkpoint directory.  Re-materialize the validated parent before
        # publishing a child so every local ancestry edge is resolvable.
        if previous is not None:
            _materialize_checkpoint(checkpoint_directory, previous)
        encoded = _materialize_checkpoint(checkpoint_directory, sealed)

        _atomic_replace(destination, encoded)
        _fsync_directory(destination.parent)
        return sealed
