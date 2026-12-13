#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Deterministic discovery scheduler for source-certified Neural tasks.

This module deliberately does not grant execution authority.  It groups exact
source certificates into normalized semantic classes and records references to
rules that an independent verified-knowledge store has admitted.  Consumers
must still verify that store before executing a rule.
"""

from __future__ import annotations

from copy import deepcopy
import json
import re
from typing import Any, Iterable, Mapping

from .knowledge import canonical_bytes, content_digest


SOURCE_CERTIFICATE_FORMAT = "skrillex.source-certificate.v1"
SOURCE_BATCH_FORMAT = "skrillex.source-certificate-batch.v1"
INTAKE_DEFERRED_FORMAT = "skrillex.neural-intake-deferred.v1"
SEMANTIC_CLASS_FORMAT = "skrillex.neural-semantic-class.v1"
TRANSLATION_RULE_FORMAT = "skrillex.neural-translation-rule.v1"
FACTORY_STATE_FORMAT = "skrillex.neural-factory-state.v1"
FACTORY_REPORT_FORMAT = "skrillex.neural-factory-report.v1"
FACTORY_STATE_BYTE_LIMIT = 16 * 1024 * 1024

DEFERRED_REASONS = frozenset({
    "source_unsupported_by_lifter",
    "certificate_incomplete",
    "source_binding_untrusted",
    "target_primitive_missing",
    "verifier_capability_missing",
    "search_bound_exhausted",
    "no_strict_improvement",
    "resource_budget_exceeded",
    "stale_contract",
    "execution_backend_unavailable",
})

_HEX_BYTES = re.compile(r"(?:[0-9a-f]{2})+")
_HEX_DIGEST = re.compile(r"[0-9a-f]{64}")
_NAME = re.compile(r"[A-Za-z][A-Za-z0-9_.:\-]{0,127}")
_TASK_ID = re.compile(r"[a-z0-9][a-z0-9_.-]{0,95}")
_FLAG_NAMES = frozenset({"CF", "PF", "AF", "ZF", "SF", "OF"})
_GRAPH_OPERATIONS = frozenset({"IAND", "IOR", "IXOR"})
_CONSTANT_OPERATIONS = frozenset({"ZERO", "ONES"})
_MAX_SOURCE_BYTES = 4096
_MAX_CERTIFICATES = 4096
_MAX_EVENTS = 4096
_ZERO_DIGEST = "0" * 64
_SOURCE_CONTRACT_KEYS = frozenset({
    "source_adapter", "source_projector", "usir_semantics",
})


class FactoryError(ValueError):
    """A source certificate or factory state is malformed or inconsistent."""


def _exact(value: object, context: str, fields: set[str]) -> dict[str, Any]:
    if type(value) is not dict:
        raise FactoryError(f"{context} must be an object")
    if set(value) != fields:
        raise FactoryError(f"{context} has unknown or missing fields")
    return value


def _text(value: object, context: str, *, maximum: int = 512) -> str:
    if (not isinstance(value, str) or not value or
            len(value.encode("utf-8")) > maximum):
        raise FactoryError(f"{context} must be bounded nonempty text")
    return value


def _name(value: object, context: str) -> str:
    if not isinstance(value, str) or not _NAME.fullmatch(value):
        raise FactoryError(f"{context} must be a stable identifier")
    return value


def _integer(value: object, context: str, *, minimum: int = 0,
             maximum: int = (1 << 63) - 1) -> int:
    if type(value) is not int or not minimum <= value <= maximum:
        raise FactoryError(f"{context} is outside the supported integer range")
    return value


def _digest(value: object, context: str, *, allow_zero: bool = False) -> str:
    if (not isinstance(value, str) or not _HEX_DIGEST.fullmatch(value) or
            (not allow_zero and value == _ZERO_DIGEST)):
        raise FactoryError(f"{context} must be a lowercase SHA-256 digest")
    return value


def _string_list(value: object, context: str, *, maximum: int = 64,
                 names: bool = False) -> list[str]:
    if type(value) is not list or len(value) > maximum:
        raise FactoryError(f"{context} must be a bounded list")
    result: list[str] = []
    for index, item in enumerate(value):
        result.append(_name(item, f"{context}[{index}]") if names else
                      _text(item, f"{context}[{index}]", maximum=128))
    if len(set(result)) != len(result):
        raise FactoryError(f"{context} contains duplicates")
    return result


def _register_list(value: object, context: str) -> list[int]:
    if type(value) is not list or len(value) > 32:
        raise FactoryError(f"{context} must be a bounded register list")
    result = [_integer(item, f"{context}[{index}]", maximum=31)
              for index, item in enumerate(value)]
    if len(set(result)) != len(result):
        raise FactoryError(f"{context} contains duplicate registers")
    return result


def _contracts(value: object, context: str = "contracts") -> dict[str, str]:
    if type(value) is not dict or not value or len(value) > 64:
        raise FactoryError(f"{context} must be a bounded nonempty mapping")
    result: dict[str, str] = {}
    for key, contract in value.items():
        result[_name(key, f"{context} name")] = _text(
            contract, f"{context}.{key}", maximum=512)
    return dict(sorted(result.items()))


def _flags(value: object, context: str) -> list[str]:
    result = _string_list(value, context, maximum=len(_FLAG_NAMES))
    if not set(result) <= _FLAG_NAMES:
        raise FactoryError(f"{context} contains an unknown x86 flag")
    return result


def _validate_graph(value: object, context: str) -> tuple[dict, int]:
    graph = _exact(value, context, {"format", "inputs", "nodes", "output"})
    _text(graph["format"], f"{context}.format", maximum=128)
    inputs = _string_list(graph["inputs"], f"{context}.inputs", maximum=3,
                          names=True)
    if not inputs:
        raise FactoryError(f"{context}.inputs must not be empty")
    nodes = graph["nodes"]
    if type(nodes) is not list or not nodes or len(nodes) > 64:
        raise FactoryError(f"{context}.nodes must be a bounded nonempty list")

    input_nodes: set[str] = set()
    for index, node in enumerate(nodes):
        if type(node) is not list or not node:
            raise FactoryError(f"{context}.nodes[{index}] must be an instruction")
        opcode = node[0]
        if opcode == "INPUT":
            if len(node) != 2 or node[1] not in inputs:
                raise FactoryError(f"{context}.nodes[{index}] has an invalid input")
            input_nodes.add(node[1])
        elif opcode in _CONSTANT_OPERATIONS:
            if len(node) != 1:
                raise FactoryError(f"{context}.nodes[{index}] has an invalid constant")
        elif opcode in _GRAPH_OPERATIONS:
            if len(node) != 3:
                raise FactoryError(f"{context}.nodes[{index}] has invalid arity")
            for operand in node[1:]:
                if type(operand) is not int or not 0 <= operand < index:
                    raise FactoryError(
                        f"{context}.nodes[{index}] is not topologically ordered")
        else:
            raise FactoryError(f"{context}.nodes[{index}] uses an unsupported opcode")
    if input_nodes != set(inputs):
        raise FactoryError(f"{context} must contain every declared input")

    output = _integer(graph["output"], f"{context}.output",
                      maximum=len(nodes) - 1)
    truth = 0
    input_positions = {name: index for index, name in enumerate(inputs)}
    for assignment in range(1 << len(inputs)):
        values: list[int] = []
        for node in nodes:
            opcode = node[0]
            if opcode == "INPUT":
                value = (assignment >> input_positions[node[1]]) & 1
            elif opcode == "ZERO":
                value = 0
            elif opcode == "ONES":
                value = 1
            elif opcode == "IAND":
                value = values[node[1]] & values[node[2]]
            elif opcode == "IOR":
                value = values[node[1]] | values[node[2]]
            else:
                value = values[node[1]] ^ values[node[2]]
            values.append(value)
        truth |= values[output] << assignment
    return deepcopy(graph), truth


def _normalized_graph(graph: dict) -> dict:
    names = {name: f"i{index}" for index, name in enumerate(graph["inputs"])}
    nodes = []
    for node in graph["nodes"]:
        if node[0] == "INPUT":
            nodes.append(["INPUT", names[node[1]]])
        else:
            nodes.append(list(node))
    return {
        "format": graph["format"],
        "inputs": [names[name] for name in graph["inputs"]],
        "nodes": nodes,
        "output": graph["output"],
    }


def _source_direct_cost(certificate: dict) -> int:
    """Return the reachable direct bitwise-operation cost of one source."""
    graph = certificate["semantics"]["graph"]
    if graph is None:
        return 0
    frontier = [graph["output"]]
    reachable: set[int] = set()
    operations = 0
    while frontier:
        index = frontier.pop()
        if index in reachable:
            continue
        reachable.add(index)
        node = graph["nodes"][index]
        if node[0] in _GRAPH_OPERATIONS:
            operations += 1
            frontier.extend(node[1:])
    return operations


def _representative_source(sources: Iterable[str], certificates: dict) -> str:
    """Choose the most optimizable source, then break ties by identity."""
    return min(sources, key=lambda identity: (
        -_source_direct_cost(certificates[identity]["certificate"]),
        identity,
    ))


def validate_source_certificate(value: object) -> dict:
    """Validate and copy a machine-derived source-certificate record."""
    certificate = _exact(value, "certificate", {
        "format", "architecture", "adapter", "usir_contract", "source",
        "semantics", "classification", "evidence",
    })
    if certificate["format"] != SOURCE_CERTIFICATE_FORMAT:
        raise FactoryError("certificate format is not supported")
    if certificate["architecture"] != "x86-64":
        raise FactoryError("certificate architecture must be x86-64")

    adapter = _exact(certificate["adapter"], "certificate.adapter",
                     {"profile", "contract"})
    if adapter["profile"] not in {"flat", "system"}:
        raise FactoryError("certificate.adapter.profile is not supported")
    _text(adapter["contract"], "certificate.adapter.contract")
    _text(certificate["usir_contract"], "certificate.usir_contract")

    source = _exact(certificate["source"], "certificate.source",
                    {"bytes", "guest_pc", "mode", "instruction_count"})
    if (not isinstance(source["bytes"], str) or
            not _HEX_BYTES.fullmatch(source["bytes"]) or
            len(source["bytes"]) // 2 > _MAX_SOURCE_BYTES):
        raise FactoryError("certificate.source.bytes must be bounded lowercase hex")
    _integer(source["guest_pc"], "certificate.source.guest_pc",
             maximum=(1 << 64) - 1)
    if source["mode"] != "long-64":
        raise FactoryError("certificate.source.mode must be long-64")
    instruction_count = _integer(
        source["instruction_count"], "certificate.source.instruction_count",
        maximum=64)

    semantics = _exact(certificate["semantics"], "certificate.semantics", {
        "kind", "width", "input_registers", "output_registers", "graph",
        "truth_table", "effects", "canonical_usir_digest",
    })
    _name(semantics["kind"], "certificate.semantics.kind")
    _integer(semantics["width"], "certificate.semantics.width",
             minimum=1, maximum=512)
    input_registers = _register_list(
        semantics["input_registers"], "certificate.semantics.input_registers")
    output_registers = _register_list(
        semantics["output_registers"], "certificate.semantics.output_registers")
    _digest(semantics["canonical_usir_digest"],
            "certificate.semantics.canonical_usir_digest")

    graph = None
    graph_truth = None
    if semantics["graph"] is not None:
        graph, graph_truth = _validate_graph(
            semantics["graph"], "certificate.semantics.graph")
    if semantics["truth_table"] is not None:
        truth = _integer(semantics["truth_table"],
                         "certificate.semantics.truth_table",
                         maximum=(1 << 256) - 1)
        if graph is None or truth != graph_truth:
            raise FactoryError("certificate truth table does not match its graph")
    elif graph is not None:
        raise FactoryError("certificate graph requires a truth table")

    effects = _exact(semantics["effects"], "certificate.semantics.effects", {
        "read_registers", "written_registers", "read_flags", "written_flags",
        "undefined_flags", "memory", "control", "flag_policy", "next_pc",
    })
    read_registers = _register_list(
        effects["read_registers"], "certificate.semantics.effects.read_registers")
    written_registers = _register_list(
        effects["written_registers"],
        "certificate.semantics.effects.written_registers")
    read_flags = _flags(effects["read_flags"],
                        "certificate.semantics.effects.read_flags")
    written_flags = _flags(effects["written_flags"],
                           "certificate.semantics.effects.written_flags")
    undefined_flags = _flags(effects["undefined_flags"],
                             "certificate.semantics.effects.undefined_flags")
    if set(written_flags) & set(undefined_flags):
        raise FactoryError("written and undefined flags must be disjoint")
    if effects["memory"] not in {
            "none", "read", "write", "read-write", "atomic", "unknown"}:
        raise FactoryError("certificate memory effect is not supported")
    if effects["control"] not in {
            "fallthrough", "direct", "conditional", "return", "exception",
            "unknown"}:
        raise FactoryError("certificate control effect is not supported")
    _text(effects["flag_policy"],
          "certificate.semantics.effects.flag_policy", maximum=128)
    _integer(effects["next_pc"], "certificate.semantics.effects.next_pc",
             maximum=(1 << 64) - 1)

    classification = _exact(
        certificate["classification"], "certificate.classification", {
            "source_status", "scheduler_status", "verifier_class",
            "deferred_reason", "required_capabilities",
            "retry_on_contract_change",
        })
    if classification["source_status"] not in {
            "certified", "unsupported", "incomplete"}:
        raise FactoryError("certificate source status is not supported")
    if classification["scheduler_status"] not in {"candidate", "deferred"}:
        raise FactoryError("certificate scheduler status is not supported")
    if classification["verifier_class"] is not None:
        _name(classification["verifier_class"],
              "certificate.classification.verifier_class")
    required_capabilities = _string_list(
        classification["required_capabilities"],
        "certificate.classification.required_capabilities", names=True)
    retry_contracts = _string_list(
        classification["retry_on_contract_change"],
        "certificate.classification.retry_on_contract_change", names=True)

    evidence = _exact(certificate["evidence"], "certificate.evidence", {
        "fresh_lift_verified", "lift_end", "bytes_consumed", "lift_digest",
    })
    if type(evidence["fresh_lift_verified"]) is not bool:
        raise FactoryError("certificate.evidence.fresh_lift_verified must be boolean")
    if evidence["lift_end"] not in {
            "input-end", "direct-branch", "conditional-branch", "return",
            "unsupported", "instruction-limit", "memory-boundary",
            "memory-instruction"}:
        raise FactoryError("certificate.evidence.lift_end is not supported")
    consumed = _integer(evidence["bytes_consumed"],
                        "certificate.evidence.bytes_consumed",
                        maximum=len(source["bytes"]) // 2)
    _digest(evidence["lift_digest"], "certificate.evidence.lift_digest")

    source_certified = classification["source_status"] == "certified"
    if source_certified and (not evidence["fresh_lift_verified"] or
                             consumed != len(source["bytes"]) // 2 or
                             instruction_count == 0):
        raise FactoryError("a certified source must cover every byte of a fresh lift")

    is_candidate = classification["scheduler_status"] == "candidate"
    if is_candidate:
        if not source_certified:
            raise FactoryError("only a certified source can be a synthesis candidate")
        if (classification["deferred_reason"] is not None or
                retry_contracts):
            raise FactoryError("a synthesis candidate cannot carry deferred state")
        if classification["verifier_class"] is None:
            raise FactoryError("a synthesis candidate requires a verifier class")
        if (semantics["kind"] != "register-bitwise-v1" or
                semantics["width"] != 64 or graph is None):
            raise FactoryError("candidate is outside the bounded bitwise class")
        if len(graph["inputs"]) != len(input_registers) or len(output_registers) != 1:
            raise FactoryError("candidate register parameters do not match its graph")
        if (read_registers != sorted(input_registers) or
                written_registers != output_registers):
            raise FactoryError("candidate effect summary does not match its registers")
        if (read_flags or effects["memory"] != "none" or
                effects["control"] != "fallthrough" or
                evidence["lift_end"] != "input-end"):
            raise FactoryError("candidate has effects outside the bounded verifier")
        if (effects["flag_policy"] != "x86-logical-result-v1" or
                set(written_flags) != {"CF", "PF", "ZF", "SF", "OF"} or
                set(undefined_flags) != {"AF"}):
            raise FactoryError("candidate flags do not match x86 logical-result semantics")
    else:
        reason = classification["deferred_reason"]
        if reason not in DEFERRED_REASONS:
            raise FactoryError("a deferred certificate requires a known reason")

    # Exercise canonical serialization here so non-JSON values fail closed.
    canonical_bytes(certificate)
    return deepcopy(certificate)


def factory_certificate_from_x64(
        x86_bytes: bytes, projection: object, *,
        source_adapter_contract: str,
        source_projector_contract: str,
        usir_contract: str) -> dict:
    """Convert one freshly checked C projection into scheduler evidence.

    This adapter does not synthesize semantic fields.  It only changes the
    representation used by the generic architecture-neutral scheduler.  The
    C certificate's canonical USIR digest remains the source-oracle receipt.
    """
    if not isinstance(x86_bytes, bytes):
        raise FactoryError("x64 factory source must be immutable bytes")
    if type(projection) is not dict:
        raise FactoryError("x64 source projection must be an object")
    try:
        from .source import validate_x64_certificate
        checked_projection = validate_x64_certificate(
            projection, x86_bytes,
            projection.get("certificate", {}).get("guest_pc"))
    except (KeyError, TypeError, ValueError) as error:
        raise FactoryError(f"x64 source projection is invalid: {error}") from error
    payload = checked_projection["certificate"]
    graph = deepcopy(payload["graph"])
    for node in graph["nodes"]:
        if node[0] == "CONST":
            node[:] = ["ONES" if node[1] == "ones" else "ZERO"]
    adapter_contract = content_digest({
        "source_adapter": _text(source_adapter_contract,
                                "source adapter contract"),
        "source_projector": _text(source_projector_contract,
                                  "source projector contract"),
    })
    flags = {"CF": 0, "PF": 1, "AF": 2, "ZF": 3, "SF": 4, "OF": 5}
    effect_mask = int(payload["effects"]["flag_writes"], 16)
    undefined_mask = int(payload["effects"]["flag_undefined"], 16)
    written_flags = sorted(name for name, bit in flags.items()
                           if effect_mask & (1 << bit) and
                           not undefined_mask & (1 << bit))
    undefined_flags = sorted(name for name, bit in flags.items()
                             if undefined_mask & (1 << bit))
    certificate = {
        "format": SOURCE_CERTIFICATE_FORMAT,
        "architecture": "x86-64",
        "adapter": {"profile": "flat", "contract": adapter_contract},
        "usir_contract": _text(usir_contract, "USIR contract"),
        "source": {
            "bytes": x86_bytes.hex(),
            "guest_pc": payload["guest_pc"],
            "mode": "long-64",
            "instruction_count": payload["source_instruction_count"],
        },
        "semantics": {
            "kind": "register-bitwise-v1",
            "width": payload["width"],
            "input_registers": list(payload["input_registers"]),
            "output_registers": [payload["output_register"]],
            "graph": graph,
            "truth_table": payload["truth_table"],
            "effects": {
                "read_registers": sorted(payload["input_registers"]),
                "written_registers": [payload["output_register"]],
                "read_flags": [],
                "written_flags": written_flags,
                "undefined_flags": undefined_flags,
                "memory": "none",
                "control": "fallthrough",
                "flag_policy": payload["flag_policy"],
                "next_pc": payload["next_pc"],
            },
            "canonical_usir_digest": payload["usir_sha256"],
        },
        "classification": {
            "source_status": "certified",
            "scheduler_status": "candidate",
            "verifier_class": "lane-independent-bitwise-v1",
            "deferred_reason": None,
            "required_capabilities": [],
            "retry_on_contract_change": [],
        },
        "evidence": {
            "fresh_lift_verified": True,
            "lift_end": "input-end",
            "bytes_consumed": payload["source_byte_count"],
            "lift_digest": content_digest({
                "source_adapter": source_adapter_contract,
                "source_projector": source_projector_contract,
                "projection": checked_projection,
            }),
        },
    }
    return validate_source_certificate(certificate)


def _source_identity_payload(certificate: dict) -> dict:
    return {
        "format": SOURCE_CERTIFICATE_FORMAT,
        "architecture": certificate["architecture"],
        "adapter": certificate["adapter"],
        "usir_contract": certificate["usir_contract"],
        "source": certificate["source"],
        "semantics": certificate["semantics"],
        "evidence": certificate["evidence"],
    }


def source_certificate_id(value: object) -> str:
    """Identify one exact source instance and all semantics dependencies."""
    return content_digest(_source_identity_payload(validate_source_certificate(value)))


def _semantic_payload(certificate: dict) -> dict:
    semantics = certificate["semantics"]
    effects = semantics["effects"]
    classification = certificate["classification"]
    if (semantics["kind"] == "register-bitwise-v1" and
            semantics["graph"] is not None and
            classification["verifier_class"] is not None):
        return {
            "format": SEMANTIC_CLASS_FORMAT,
            "verifier_class": classification["verifier_class"],
            "input_count": len(semantics["graph"]["inputs"]),
            "truth_table": semantics["truth_table"],
            "width": semantics["width"],
            "observable_effects": {
                "register_writes": "one-full-register",
                "flag_policy": effects["flag_policy"],
                "read_flags": sorted(effects["read_flags"]),
                "written_flags": sorted(effects["written_flags"]),
                "undefined_flags": sorted(effects["undefined_flags"]),
                "memory": effects["memory"],
                "control": effects["control"],
                "exceptions": "none",
            },
        }
    observable = {
        "width": semantics["width"],
        "input_register_parameters": len(semantics["input_registers"]),
        "output_register_parameters": len(semantics["output_registers"]),
        "read_flags": sorted(effects["read_flags"]),
        "written_flags": sorted(effects["written_flags"]),
        "undefined_flags": sorted(effects["undefined_flags"]),
        "memory": effects["memory"],
        "control": effects["control"],
        "flag_policy": effects["flag_policy"],
    }
    if semantics["graph"] is not None:
        function = {
            "representation": "normalized-bitwise-graph",
            "graph": _normalized_graph(semantics["graph"]),
            "truth_table": semantics["truth_table"],
        }
    else:
        function = {
            "representation": "canonical-usir",
            "canonical_usir_digest": semantics["canonical_usir_digest"],
        }
    return {
        "format": SEMANTIC_CLASS_FORMAT,
        "kind": semantics["kind"],
        "function": function,
        "observable_contract": observable,
    }


def semantic_class_id(value: object) -> str:
    """Identify a register-parameterized semantic function and observables."""
    return content_digest(_semantic_payload(validate_source_certificate(value)))


def translation_rule_id(semantic_id: str,
                        contracts: Mapping[str, str]) -> str:
    """Bind a semantic class to all target/proof/backend contracts."""
    _digest(semantic_id, "semantic class id")
    checked_contracts = _contracts(dict(contracts), "translation contracts")
    return content_digest({
        "format": TRANSLATION_RULE_FORMAT,
        "semantic_class_id": semantic_id,
        "contracts": checked_contracts,
    })


def _state_rule_contracts(contracts: Mapping[str, str]) -> dict[str, str]:
    """Source discovery contracts rekey certificates, not target rules."""
    return {key: value for key, value in contracts.items()
            if key not in _SOURCE_CONTRACT_KEYS}


def make_source_batch(certificates: Iterable[object]) -> dict:
    checked = [validate_source_certificate(item) for item in certificates]
    if not checked or len(checked) > _MAX_CERTIFICATES:
        raise FactoryError("source batch must contain a bounded nonempty list")
    identities = [source_certificate_id(item) for item in checked]
    if len(set(identities)) != len(identities):
        raise FactoryError("source batch contains duplicate exact certificates")
    checked = [item for _, item in sorted(zip(identities, checked))]
    payload = {"format": SOURCE_BATCH_FORMAT, "certificates": checked}
    payload["integrity"] = content_digest(payload)
    return payload


def validate_source_batch(value: object) -> dict:
    batch = _exact(value, "source batch", {"format", "certificates", "integrity"})
    if batch["format"] != SOURCE_BATCH_FORMAT:
        raise FactoryError("source batch format is not supported")
    _digest(batch["integrity"], "source batch integrity")
    certificates = batch["certificates"]
    if (type(certificates) is not list or not certificates or
            len(certificates) > _MAX_CERTIFICATES):
        raise FactoryError("source batch must contain a bounded nonempty list")
    checked = [validate_source_certificate(item) for item in certificates]
    identities = [source_certificate_id(item) for item in checked]
    if identities != sorted(identities) or len(set(identities)) != len(identities):
        raise FactoryError("source batch certificates are duplicate or noncanonical")
    payload = {"format": SOURCE_BATCH_FORMAT, "certificates": checked}
    if content_digest(payload) != batch["integrity"]:
        raise FactoryError("source batch integrity does not match its content")
    result = deepcopy(payload)
    result["integrity"] = batch["integrity"]
    return result


def _seal_state(payload: dict) -> dict:
    result = deepcopy(payload)
    result.pop("integrity", None)
    result["integrity"] = content_digest(result)
    return result


def new_factory_state(contracts: Mapping[str, str]) -> dict:
    """Create an empty, evidence-only scheduler ledger."""
    return _seal_state({
        "format": FACTORY_STATE_FORMAT,
        "generation": 0,
        "contracts": _contracts(dict(contracts)),
        "intake_deferred": {},
        "certificates": {},
        "classes": {},
        "ready": [],
        "in_progress": [],
        "deferred": [],
        "completed": [],
        "reused": [],
        "unbound": [],
        "events": [],
    })


def _validate_deferred(value: object, context: str) -> dict:
    record = _exact(value, context, {
        "reason", "required_capabilities", "observed_contracts",
        "retry_on_contract_change",
    })
    if record["reason"] not in DEFERRED_REASONS:
        raise FactoryError(f"{context}.reason is not supported")
    _string_list(record["required_capabilities"],
                 f"{context}.required_capabilities", names=True)
    retry = _string_list(record["retry_on_contract_change"],
                         f"{context}.retry_on_contract_change", names=True)
    observed = record["observed_contracts"]
    if type(observed) is not dict or set(observed) != set(retry):
        raise FactoryError(f"{context}.observed_contracts does not match retry keys")
    for key, contract in observed.items():
        _name(key, f"{context}.observed contract name")
        if contract is not None:
            _text(contract, f"{context}.observed_contracts.{key}")
    return record


def validate_intake_deferred(value: object) -> dict:
    """Validate one exact task request with structured source-defer evidence."""
    record = _exact(value, "intake deferred record", {
        "format", "task_id", "source", "source_contracts", "reason",
        "source_reason", "lift_status", "lift_end", "bytes_consumed",
        "stop_offset", "needs_more", "failing_usir_instruction",
        "required_capabilities", "retry_policy",
    })
    if record["format"] != INTAKE_DEFERRED_FORMAT:
        raise FactoryError("intake deferred format is not supported")
    if (not isinstance(record["task_id"], str) or
            not _TASK_ID.fullmatch(record["task_id"])):
        raise FactoryError("intake deferred task id is invalid")
    source = _exact(record["source"], "intake deferred source",
                    {"architecture", "bytes", "guest_pc", "mode"})
    if (not isinstance(source["bytes"], str) or
            not _HEX_BYTES.fullmatch(source["bytes"]) or
            len(source["bytes"]) // 2 > _MAX_SOURCE_BYTES):
        raise FactoryError("intake deferred source bytes are invalid")
    source_size = len(source["bytes"]) // 2
    _integer(source["guest_pc"], "intake deferred guest PC",
             maximum=(1 << 64) - 1 - source_size)
    if source["architecture"] != "x86-64" or source["mode"] != "long-64":
        raise FactoryError("intake deferred source mode is not supported")
    contracts = _exact(record["source_contracts"],
                       "intake deferred source contracts", {
                           "source_adapter", "source_projector", "usir_semantics",
                       })
    for name, contract in contracts.items():
        _text(contract, f"intake deferred source contract {name}")
    if record["reason"] not in {
            "source_unsupported_by_lifter", "certificate_incomplete"}:
        raise FactoryError("intake deferred reason is not supported")
    _text(record["source_reason"], "intake deferred source reason", maximum=96)
    _text(record["lift_status"], "intake deferred lift status", maximum=96)
    _integer(record["lift_end"], "intake deferred lift end", maximum=255)
    _integer(record["bytes_consumed"], "intake deferred bytes consumed",
             maximum=source_size)
    _integer(record["stop_offset"], "intake deferred stop offset",
             maximum=source_size)
    _integer(record["needs_more"], "intake deferred needs-more", maximum=1)
    failing = record["failing_usir_instruction"]
    if failing is not None:
        _integer(failing, "intake deferred failing USIR instruction",
                 maximum=4095)
    _string_list(record["required_capabilities"],
                 "intake deferred required capabilities", names=True)
    if record["retry_policy"] != "reprobe-each-factory-cycle":
        raise FactoryError("intake deferred retry policy is not supported")
    canonical_bytes(record)
    return deepcopy(record)


def intake_deferred_id(value: object) -> str:
    record = validate_intake_deferred(value)
    return content_digest({
        "format": INTAKE_DEFERRED_FORMAT,
        "source": record["source"],
        "source_contracts": record["source_contracts"],
    })


def validate_factory_state(value: object) -> dict:
    state = _exact(value, "factory state", {
        "format", "generation", "contracts", "intake_deferred",
        "certificates", "classes",
        "ready", "in_progress", "deferred", "completed", "reused",
        "unbound", "events", "integrity",
    })
    if state["format"] != FACTORY_STATE_FORMAT:
        raise FactoryError("factory state format is not supported")
    _integer(state["generation"], "factory state generation")
    contracts = _contracts(state["contracts"])
    _digest(state["integrity"], "factory state integrity")
    payload = deepcopy(state)
    del payload["integrity"]
    if content_digest(payload) != state["integrity"]:
        raise FactoryError("factory state integrity does not match its content")

    intake_deferred = state["intake_deferred"]
    if (type(intake_deferred) is not dict or
            len(intake_deferred) > _MAX_CERTIFICATES):
        raise FactoryError("intake deferred records must be a bounded mapping")
    for identity, raw_record in intake_deferred.items():
        _digest(identity, "intake deferred map key")
        record = validate_intake_deferred(raw_record)
        if identity != intake_deferred_id(record):
            raise FactoryError("intake deferred map key does not match content")

    certificates = state["certificates"]
    if type(certificates) is not dict or len(certificates) > _MAX_CERTIFICATES:
        raise FactoryError("factory certificates must be a bounded mapping")
    for identity, record_value in certificates.items():
        _digest(identity, "source certificate map key")
        record = _exact(record_value, f"certificate record {identity}",
                        {"semantic_class_id", "certificate"})
        certificate = validate_source_certificate(record["certificate"])
        if identity != source_certificate_id(certificate):
            raise FactoryError("source certificate map key does not match content")
        if record["semantic_class_id"] != semantic_class_id(certificate):
            raise FactoryError("source certificate semantic class does not match")

    classes = state["classes"]
    if type(classes) is not dict or len(classes) > _MAX_CERTIFICATES:
        raise FactoryError("semantic classes must be a bounded mapping")
    statuses: dict[str, set[str]] = {
        "ready": set(), "in_progress": set(), "deferred": set(),
        "completed": set(),
    }
    for semantic_id, class_value in classes.items():
        _digest(semantic_id, "semantic class map key")
        record = _exact(class_value, f"semantic class {semantic_id}", {
            "sources", "representative", "status", "attempt_count",
            "translation_rule_id", "verified_reference", "deferred",
        })
        sources = record["sources"]
        if (type(sources) is not list or not sources or sources != sorted(sources) or
                len(set(sources)) != len(sources)):
            raise FactoryError("semantic class sources must be sorted and unique")
        for source_id in sources:
            _digest(source_id, "semantic class source id")
            if (source_id not in certificates or
                    certificates[source_id]["semantic_class_id"] != semantic_id):
                raise FactoryError("semantic class references an inconsistent source")
        if record["representative"] != _representative_source(
                sources, certificates):
            raise FactoryError(
                "semantic representative must have maximum direct source cost")
        status = record["status"]
        if status not in statuses:
            raise FactoryError("semantic class status is not supported")
        statuses[status].add(semantic_id)
        _integer(record["attempt_count"], "semantic class attempt count")
        if status == "completed":
            _digest(record["translation_rule_id"], "translation rule id")
            if record["translation_rule_id"] != translation_rule_id(
                    semantic_id, _state_rule_contracts(contracts)):
                raise FactoryError("translation rule id is stale")
            reference = _exact(record["verified_reference"],
                               "verified knowledge reference", {
                                   "knowledge_store_digest",
                                   "verified_entry_digest", "authority",
                               })
            _digest(reference["knowledge_store_digest"],
                    "verified knowledge store digest")
            _digest(reference["verified_entry_digest"],
                    "verified entry digest")
            if reference["authority"] != "external-verified-knowledge":
                raise FactoryError("factory cannot grant execution authority")
            if record["deferred"] is not None:
                raise FactoryError("completed class cannot be deferred")
        elif status == "deferred":
            if (record["translation_rule_id"] is not None or
                    record["verified_reference"] is not None):
                raise FactoryError("deferred class cannot reference a rule")
            _validate_deferred(record["deferred"], "semantic deferred record")
        else:
            if any(record[field] is not None for field in (
                    "translation_rule_id", "verified_reference", "deferred")):
                raise FactoryError("pending class contains terminal state")

    for field in ("ready", "in_progress", "deferred", "completed"):
        queue = state[field]
        if (type(queue) is not list or queue != sorted(queue) or
                len(set(queue)) != len(queue)):
            raise FactoryError(f"factory {field} queue must be sorted and unique")
        for semantic_id in queue:
            _digest(semantic_id, f"factory {field} id")
        if set(queue) != statuses[field]:
            raise FactoryError(f"factory {field} queue does not match class states")

    reused = state["reused"]
    if type(reused) is not list or len(reused) > _MAX_CERTIFICATES:
        raise FactoryError("factory reused records must be bounded")
    reused_sources: set[str] = set()
    reuse_order: list[str] = []
    for record_value in reused:
        record = _exact(record_value, "reuse record", {
            "source_certificate_id", "semantic_class_id", "translation_rule_id",
            "execution_authority",
        })
        source_id = _digest(record["source_certificate_id"],
                            "reused source certificate id")
        semantic_id = _digest(record["semantic_class_id"],
                              "reused semantic class id")
        _digest(record["translation_rule_id"], "reused translation rule id")
        if record["execution_authority"] is not False:
            raise FactoryError("reuse record cannot grant execution authority")
        if source_id in reused_sources:
            raise FactoryError("source certificate is reused more than once")
        reused_sources.add(source_id)
        reuse_order.append(source_id)
        if (source_id not in certificates or semantic_id not in classes or
                classes[semantic_id]["status"] != "completed" or
                certificates[source_id]["semantic_class_id"] != semantic_id or
                record["translation_rule_id"] !=
                classes[semantic_id]["translation_rule_id"]):
            raise FactoryError("reuse record is not backed by a completed class")
    if reuse_order != sorted(reuse_order):
        raise FactoryError("factory reused records must be canonical")

    unbound = state["unbound"]
    if type(unbound) is not list or len(unbound) > _MAX_CERTIFICATES:
        raise FactoryError("factory unbound records must be bounded")
    unbound_sources: set[str] = set()
    unbound_order: list[str] = []
    for record_value in unbound:
        record = _exact(record_value, "unbound record", {
            "source_certificate_id", "semantic_class_id", "translation_rule_id",
            "reason", "source_direct_cost", "target_direct_cost",
            "execution_authority",
        })
        source_id = _digest(record["source_certificate_id"],
                            "unbound source certificate id")
        semantic_id = _digest(record["semantic_class_id"],
                              "unbound semantic class id")
        _digest(record["translation_rule_id"], "unbound translation rule id")
        source_cost = _integer(record["source_direct_cost"],
                               "unbound source direct cost", maximum=64)
        target_cost = _integer(record["target_direct_cost"],
                               "unbound target direct cost", maximum=64)
        if (record["reason"] != "no_strict_improvement" or
                record["execution_authority"] is not False):
            raise FactoryError("unbound record cannot grant execution authority")
        if target_cost < source_cost:
            raise FactoryError("an improving source cannot be recorded as unbound")
        if source_id in reused_sources or source_id in unbound_sources:
            raise FactoryError("source certificate has duplicate terminal outcomes")
        unbound_sources.add(source_id)
        unbound_order.append(source_id)
        if (source_id not in certificates or semantic_id not in classes or
                classes[semantic_id]["status"] != "completed" or
                certificates[source_id]["semantic_class_id"] != semantic_id or
                record["translation_rule_id"] !=
                classes[semantic_id]["translation_rule_id"] or
                source_cost != _source_direct_cost(
                    certificates[source_id]["certificate"])):
            raise FactoryError("unbound record is not backed by a completed class")
    if unbound_order != sorted(unbound_order):
        raise FactoryError("factory unbound records must be canonical")

    for semantic_id in state["completed"]:
        record = classes[semantic_id]
        expected_outcomes = set(record["sources"]) - {record["representative"]}
        actual_outcomes = {
            source_id for source_id in reused_sources | unbound_sources
            if certificates[source_id]["semantic_class_id"] == semantic_id
        }
        if actual_outcomes != expected_outcomes:
            raise FactoryError(
                "completed class does not account for every nonrepresentative source")

    events = state["events"]
    if type(events) is not list or len(events) > _MAX_EVENTS:
        raise FactoryError("factory events must be bounded")
    for index, event_value in enumerate(events):
        event = _exact(event_value, f"factory event {index}", {
            "sequence", "event", "source_certificate_id",
            "semantic_class_id", "detail",
        })
        if event["sequence"] != index:
            raise FactoryError("factory event sequence is not contiguous")
        _name(event["event"], "factory event name")
        if event["source_certificate_id"] is not None:
            _digest(event["source_certificate_id"], "factory event source id")
        if event["semantic_class_id"] is not None:
            _digest(event["semantic_class_id"], "factory event semantic id")
        _text(event["detail"], "factory event detail")
    return deepcopy(state)


def _event(payload: dict, event: str, *, source_id: str | None,
           semantic_id: str | None, detail: str) -> None:
    if len(payload["events"]) >= _MAX_EVENTS:
        payload["events"] = payload["events"][-(_MAX_EVENTS - 1):]
        for sequence, retained in enumerate(payload["events"]):
            retained["sequence"] = sequence
    payload["events"].append({
        "sequence": len(payload["events"]),
        "event": event,
        "source_certificate_id": source_id,
        "semantic_class_id": semantic_id,
        "detail": detail,
    })


def _next_generation(state: dict) -> dict:
    state["generation"] += 1
    for queue in ("ready", "in_progress", "deferred", "completed"):
        state[queue].sort()
    state["reused"].sort(key=lambda item: item["source_certificate_id"])
    state["unbound"].sort(key=lambda item: item["source_certificate_id"])
    return _seal_state(state)


def _deferred_record(classification: dict, contracts: dict) -> dict:
    retry = sorted(classification["retry_on_contract_change"])
    return {
        "reason": classification["deferred_reason"],
        "required_capabilities": sorted(classification["required_capabilities"]),
        "observed_contracts": {key: contracts.get(key) for key in retry},
        "retry_on_contract_change": retry,
    }


def _clear_class_outcomes(payload: dict, semantic_id: str) -> None:
    payload["reused"] = [
        item for item in payload["reused"]
        if item["semantic_class_id"] != semantic_id
    ]
    payload["unbound"] = [
        item for item in payload["unbound"]
        if item["semantic_class_id"] != semantic_id
    ]


def _requeue_completed(payload: dict, semantic_id: str, detail: str) -> None:
    record = payload["classes"][semantic_id]
    if record["status"] != "completed":
        raise FactoryError("only a completed class can be requeued")
    record["status"] = "ready"
    record["translation_rule_id"] = None
    record["verified_reference"] = None
    payload["completed"].remove(semantic_id)
    payload["ready"].append(semantic_id)
    _clear_class_outcomes(payload, semantic_id)
    _event(payload, "requeued", source_id=record["representative"],
           semantic_id=semantic_id, detail=detail)


def record_intake_deferred(state_value: object, record_value: object) -> dict:
    """Persist a structured source-adapter defer without inventing semantics."""
    state = validate_factory_state(state_value)
    record = validate_intake_deferred(record_value)
    identity = intake_deferred_id(record)
    if state["intake_deferred"].get(identity) == record:
        return state
    payload = deepcopy(state)
    del payload["integrity"]
    payload["intake_deferred"][identity] = record
    _event(payload, "intake-deferred", source_id=identity, semantic_id=None,
           detail=record["reason"])
    return _next_generation(payload)


def resolve_intake_deferred(state_value: object, identity: str) -> dict:
    """Remove source-defer evidence after the exact request certifies."""
    state = validate_factory_state(state_value)
    _digest(identity, "intake deferred id")
    if identity not in state["intake_deferred"]:
        return state
    payload = deepcopy(state)
    del payload["integrity"]
    del payload["intake_deferred"][identity]
    _event(payload, "intake-resolved", source_id=identity, semantic_id=None,
           detail="fresh source certification succeeded")
    return _next_generation(payload)


def ingest_batch(state_value: object, batch_value: object) -> dict:
    """Add exact certificates, scheduling one task per semantic class."""
    state = validate_factory_state(state_value)
    batch = validate_source_batch(batch_value)
    payload = deepcopy(state)
    del payload["integrity"]

    for certificate in batch["certificates"]:
        source_id = source_certificate_id(certificate)
        semantic_id = semantic_class_id(certificate)
        if source_id in payload["certificates"]:
            raise FactoryError("source certificate already exists in factory state")
        payload["certificates"][source_id] = {
            "semantic_class_id": semantic_id,
            "certificate": deepcopy(certificate),
        }
        classification = certificate["classification"]
        if semantic_id not in payload["classes"]:
            if classification["scheduler_status"] == "candidate":
                status = "ready"
                deferred = None
            else:
                status = "deferred"
                deferred = _deferred_record(classification, payload["contracts"])
            payload["classes"][semantic_id] = {
                "sources": [source_id],
                "representative": source_id,
                "status": status,
                "attempt_count": 0,
                "translation_rule_id": None,
                "verified_reference": None,
                "deferred": deferred,
            }
            payload[status].append(semantic_id)
        else:
            record = payload["classes"][semantic_id]
            old_representative = record["representative"]
            representative = payload["certificates"][old_representative][
                "certificate"]
            if (representative["classification"]["scheduler_status"] !=
                    classification["scheduler_status"]):
                raise FactoryError(
                    "one semantic class has conflicting scheduler classifications")
            record["sources"].append(source_id)
            record["sources"].sort()
            record["representative"] = _representative_source(
                record["sources"], payload["certificates"])
            if record["status"] == "completed":
                _requeue_completed(
                    payload, semantic_id,
                    "new source requires authoritative binding",
                )
            elif (record["status"] == "deferred" and
                  record["deferred"]["reason"] == "no_strict_improvement" and
                  _source_direct_cost(certificate) >
                  _source_direct_cost(representative)):
                record["status"] = "ready"
                record["deferred"] = None
                payload["deferred"].remove(semantic_id)
                payload["ready"].append(semantic_id)
                _event(payload, "requeued", source_id=record["representative"],
                       semantic_id=semantic_id,
                       detail="higher-cost equivalent source discovered")
        _event(payload, "ingested", source_id=source_id,
               semantic_id=semantic_id,
               detail=classification["scheduler_status"])
    return _next_generation(payload)


def claim_next(state_value: object) -> tuple[dict, dict | None]:
    """Claim the next deterministic ready class without blocking on deferred work."""
    state = validate_factory_state(state_value)
    if not state["ready"]:
        return state, None
    payload = deepcopy(state)
    del payload["integrity"]
    semantic_id = payload["ready"].pop(0)
    payload["in_progress"].append(semantic_id)
    record = payload["classes"][semantic_id]
    record["status"] = "in_progress"
    record["attempt_count"] += 1
    source_id = record["representative"]
    _event(payload, "claimed", source_id=source_id, semantic_id=semantic_id,
           detail="synthesis requested")
    next_state = _next_generation(payload)
    request = {
        "action": "synthesize",
        "semantic_class_id": semantic_id,
        "source_certificate_id": source_id,
        "translation_rule_id": translation_rule_id(
            semantic_id, _state_rule_contracts(next_state["contracts"])),
        "certificate": deepcopy(
            next_state["certificates"][source_id]["certificate"]),
        "execution_authority": False,
    }
    return next_state, request


def record_verified_rule(state_value: object, semantic_id: str, *,
                         knowledge_store_digest: str,
                         verified_entry_digest: str,
                         bound_source_ids: Iterable[str] | None = None,
                         target_direct_cost: int | None = None) -> dict:
    """Record an external proof reference; this ledger remains non-authoritative."""
    state = validate_factory_state(state_value)
    _digest(semantic_id, "semantic class id")
    _digest(knowledge_store_digest, "knowledge store digest")
    _digest(verified_entry_digest, "verified entry digest")
    if semantic_id not in state["classes"]:
        raise FactoryError("semantic class is not known")
    if state["classes"][semantic_id]["status"] != "in_progress":
        raise FactoryError("semantic class is not an active synthesis task")
    payload = deepcopy(state)
    del payload["integrity"]
    record = payload["classes"][semantic_id]
    sources = set(record["sources"])
    if bound_source_ids is None:
        bound = set(sources)
    else:
        bound_items = list(bound_source_ids)
        bound = {
            _digest(source_id, "bound source certificate id")
            for source_id in bound_items
        }
        if len(bound) != len(bound_items) or not bound <= sources:
            raise FactoryError("bound source set is duplicate or outside the class")
        if record["representative"] not in bound:
            raise FactoryError("verified representative must have a source binding")
        if target_direct_cost is None:
            raise FactoryError("explicit source outcomes require target direct cost")
    if target_direct_cost is not None:
        target_cost = _integer(target_direct_cost, "target direct cost", maximum=64)
        for source_id in sources:
            source_cost = _source_direct_cost(
                payload["certificates"][source_id]["certificate"])
            if (source_id in bound) != (target_cost < source_cost):
                raise FactoryError("source binding outcome disagrees with strict cost")
    else:
        target_cost = None
    rule_id = translation_rule_id(
        semantic_id, _state_rule_contracts(payload["contracts"]))
    record["status"] = "completed"
    record["translation_rule_id"] = rule_id
    record["verified_reference"] = {
        "knowledge_store_digest": knowledge_store_digest,
        "verified_entry_digest": verified_entry_digest,
        "authority": "external-verified-knowledge",
    }
    payload["in_progress"].remove(semantic_id)
    payload["completed"].append(semantic_id)
    _clear_class_outcomes(payload, semantic_id)
    for source_id in record["sources"]:
        if source_id == record["representative"]:
            continue
        if source_id in bound:
            payload["reused"].append({
                "source_certificate_id": source_id,
                "semantic_class_id": semantic_id,
                "translation_rule_id": rule_id,
                "execution_authority": False,
            })
        else:
            source_cost = _source_direct_cost(
                payload["certificates"][source_id]["certificate"])
            payload["unbound"].append({
                "source_certificate_id": source_id,
                "semantic_class_id": semantic_id,
                "translation_rule_id": rule_id,
                "reason": "no_strict_improvement",
                "source_direct_cost": source_cost,
                "target_direct_cost": target_cost,
                "execution_authority": False,
            })
            _event(payload, "source-unbound", source_id=source_id,
                   semantic_id=semantic_id, detail="no_strict_improvement")
    _event(payload, "completed", source_id=record["representative"],
           semantic_id=semantic_id, detail="external verified rule referenced")
    return _next_generation(payload)


def defer_task(state_value: object, semantic_id: str, *, reason: str,
               required_capabilities: Iterable[str] = (),
               retry_on_contract_change: Iterable[str] = ()) -> dict:
    state = validate_factory_state(state_value)
    _digest(semantic_id, "semantic class id")
    if reason not in DEFERRED_REASONS:
        raise FactoryError("deferred reason is not supported")
    capabilities = sorted(_string_list(
        list(required_capabilities), "required capabilities", names=True))
    retry = sorted(_string_list(
        list(retry_on_contract_change), "retry contracts", names=True))
    if (semantic_id not in state["classes"] or
            state["classes"][semantic_id]["status"] != "in_progress"):
        raise FactoryError("only an active synthesis task can be deferred")
    payload = deepcopy(state)
    del payload["integrity"]
    record = payload["classes"][semantic_id]
    record["status"] = "deferred"
    record["deferred"] = {
        "reason": reason,
        "required_capabilities": capabilities,
        "observed_contracts": {key: payload["contracts"].get(key)
                               for key in retry},
        "retry_on_contract_change": retry,
    }
    payload["in_progress"].remove(semantic_id)
    payload["deferred"].append(semantic_id)
    _event(payload, "deferred", source_id=record["representative"],
           semantic_id=semantic_id, detail=reason)
    return _next_generation(payload)


def invalidate_completed(state_value: object,
                         semantic_ids: Iterable[str] | None = None, *,
                         detail: str = "authoritative knowledge unavailable") -> dict:
    """Requeue completed classes whose external authority is unavailable."""
    state = validate_factory_state(state_value)
    _text(detail, "invalidation detail")
    if semantic_ids is None:
        selected = set(state["completed"])
    else:
        items = list(semantic_ids)
        selected = {_digest(item, "invalidated semantic class id")
                    for item in items}
        if len(selected) != len(items):
            raise FactoryError("invalidated semantic class ids contain duplicates")
    if not selected <= set(state["completed"]):
        raise FactoryError("only completed semantic classes can be invalidated")
    if not selected:
        return state
    payload = deepcopy(state)
    del payload["integrity"]
    for semantic_id in sorted(selected):
        _requeue_completed(payload, semantic_id, detail)
    return _next_generation(payload)


def update_contracts(state_value: object,
                     contracts: Mapping[str, str]) -> dict:
    """Invalidate target rules and selectively requeue deferred classes."""
    state = validate_factory_state(state_value)
    checked = _contracts(dict(contracts))
    if checked == state["contracts"]:
        return state
    payload = deepcopy(state)
    del payload["integrity"]
    payload["contracts"] = checked

    # A translation identity binds every target contract.  Any change makes
    # completed and in-flight work stale, even if a particular deferred reason
    # only depends on a narrower subset.
    for semantic_id in list(payload["completed"]):
        record = payload["classes"][semantic_id]
        record["status"] = "ready"
        record["translation_rule_id"] = None
        record["verified_reference"] = None
        payload["completed"].remove(semantic_id)
        payload["ready"].append(semantic_id)
        _event(payload, "invalidated", source_id=record["representative"],
               semantic_id=semantic_id, detail="translation contract changed")
    payload["reused"] = []
    payload["unbound"] = []
    for semantic_id in list(payload["in_progress"]):
        record = payload["classes"][semantic_id]
        record["status"] = "ready"
        payload["in_progress"].remove(semantic_id)
        payload["ready"].append(semantic_id)
        _event(payload, "requeued", source_id=record["representative"],
               semantic_id=semantic_id, detail="translation contract changed")
    for semantic_id in list(payload["deferred"]):
        record = payload["classes"][semantic_id]
        deferred = record["deferred"]
        changed = any(
            deferred["observed_contracts"].get(key) != checked.get(key)
            for key in deferred["retry_on_contract_change"])
        if not changed:
            continue
        record["status"] = "ready"
        record["deferred"] = None
        payload["deferred"].remove(semantic_id)
        payload["ready"].append(semantic_id)
        _event(payload, "requeued", source_id=record["representative"],
               semantic_id=semantic_id, detail="relevant contract changed")
    return _next_generation(payload)


def serialize_factory_state(state_value: object) -> bytes:
    encoded = canonical_bytes(validate_factory_state(state_value)) + b"\n"
    if len(encoded) > FACTORY_STATE_BYTE_LIMIT:
        raise FactoryError("factory state exceeds the serialized size bound")
    return encoded


def parse_factory_state(data: bytes | str) -> dict:
    if isinstance(data, bytes):
        if len(data) > FACTORY_STATE_BYTE_LIMIT:
            raise FactoryError("factory state exceeds the input bound")
        try:
            data = data.decode("utf-8")
        except UnicodeDecodeError as error:
            raise FactoryError("factory state is not UTF-8") from error
    if (not isinstance(data, str) or
            len(data.encode("utf-8")) > FACTORY_STATE_BYTE_LIMIT):
        raise FactoryError("factory state must be bounded UTF-8 text")
    def reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict:
        result: dict[str, Any] = {}
        for key, item in pairs:
            if key in result:
                raise FactoryError(f"factory state repeats JSON key {key!r}")
            result[key] = item
        return result

    try:
        value = json.loads(data, object_pairs_hook=reject_duplicate_keys)
    except (json.JSONDecodeError, RecursionError) as error:
        raise FactoryError(f"factory state is not valid JSON: {error}") from error
    return validate_factory_state(value)


def build_report(state_value: object, *, isa_coverage: object | None = None,
                 knowledge_metrics: object | None = None) -> dict:
    """Build a deterministic report without inventing unavailable telemetry."""
    state = validate_factory_state(state_value)
    deferred_by_reason = {reason: 0 for reason in sorted(DEFERRED_REASONS)}
    for semantic_id in state["deferred"]:
        deferred_by_reason[state["classes"][semantic_id]["deferred"]["reason"]] += 1
    for item in state["intake_deferred"].values():
        deferred_by_reason[item["reason"]] += 1
    deferred_by_reason = {key: count for key, count in deferred_by_reason.items()
                          if count}
    unbound_by_reason: dict[str, int] = {}
    for item in state["unbound"]:
        reason = item["reason"]
        unbound_by_reason[reason] = unbound_by_reason.get(reason, 0) + 1
    unbound_by_reason = dict(sorted(unbound_by_reason.items()))
    certified_sources = sum(
        record["certificate"]["classification"]["source_status"] == "certified"
        for record in state["certificates"].values())
    reused = len(state["reused"])
    reuse = {
        "available": certified_sources != 0,
        "numerator": reused,
        "denominator": certified_sources,
        "value_millionths": (reused * 1_000_000 // certified_sources
                              if certified_sources else None),
    }
    if isa_coverage is None:
        coverage = {"available": False, "reason": "no validated ISA coverage receipt"}
    else:
        canonical_bytes(isa_coverage)
        coverage = {"available": True, "receipt": deepcopy(isa_coverage)}
    if knowledge_metrics is None:
        metrics = {"available": False,
                   "reason": "no verified knowledge metrics receipt"}
        knowledge_bytes = {
            "available": False,
            "reason": "no verified knowledge store receipt",
        }
        search_efficiency = {
            "available": False,
            "reason": "no verified search-efficiency receipt",
        }
    else:
        canonical_bytes(knowledge_metrics)
        metrics = {"available": True, "receipt": deepcopy(knowledge_metrics)}
        measured_bytes = knowledge_metrics.get("store_bytes") \
            if type(knowledge_metrics) is dict else None
        knowledge_bytes = ({"available": True, "bytes": measured_bytes}
                           if type(measured_bytes) is int and measured_bytes >= 0
                           else {"available": False,
                                 "reason": "receipt has no disk measurement"})
        measured_search = knowledge_metrics.get("search_efficiency") \
            if type(knowledge_metrics) is dict else None
        search_efficiency = ({"available": True,
                              "receipt": deepcopy(measured_search)}
                             if type(measured_search) is dict
                             else {"available": False,
                                   "reason": "receipt has no search measurement"})
    report = {
        "format": FACTORY_REPORT_FORMAT,
        "factory_generation": state["generation"],
        "factory_state_digest": state["integrity"],
        "inventory": {
            "source_instances_discovered": len(state["certificates"]),
            "intake_deferred_sources": len(state["intake_deferred"]),
            "semantic_classes_discovered": len(state["classes"]),
            "synthesis_ready": len(state["ready"]),
            "synthesis_in_progress": len(state["in_progress"]),
            "completed_semantic_classes": len(state["completed"]),
            "proved_translation_rules": len({
                state["classes"][semantic_id]["translation_rule_id"]
                for semantic_id in state["completed"]}),
            "reused_source_instances": reused,
            "unbound_source_instances": len(state["unbound"]),
            "unbound_by_reason": unbound_by_reason,
            "deferred_tasks": (len(state["deferred"]) +
                               len(state["intake_deferred"])),
            "deferred_by_reason": deferred_by_reason,
        },
        "knowledge_reuse": reuse,
        "search_efficiency": search_efficiency,
        "isa_coverage": coverage,
        "coverage": {
            "encoding": {
                "available": False,
                "reason": "no validated encoding-universe coverage receipt",
            },
            "semantics": {
                "available": False,
                "reason": "no validated semantic-universe coverage receipt",
            },
            "system_behavior": {
                "available": False,
                "reason": "no validated system-behavior coverage receipt",
            },
            "confirmed_execution": {
                "available": False,
                "reason": "no validated hardware/reference execution receipt",
            },
        },
        "learning_progress": {
            "learned_instruction_census": {
                "available": False,
                "reason": "no normalized learned-instruction census receipt",
            },
            "learned_encoding_census": {
                "available": False,
                "reason": "no normalized learned-encoding census receipt",
            },
            "unknown_semantics_generalization": {
                "available": False,
                "reason": "no held-out unknown-semantics evaluation receipt",
            },
        },
        "correctness": {
            "differential_reference_discrepancies": {
                "available": False,
                "reason": "no differential/reference-execution receipt",
            },
        },
        "verified_knowledge_metrics": metrics,
        "authority": {
            "scheduler_execution_authority": False,
            "production_authority": "external-verified-knowledge",
        },
        "resources": {
            "scheduler_state_bytes": len(serialize_factory_state(state)),
            "knowledge_store_bytes": knowledge_bytes,
            "ram": {"available": False, "reason": "not measured"},
            "vram": {"available": False, "reason": "not measured"},
            "cpu": {"available": False, "reason": "not measured"},
            "learning_speed": {
                "available": False,
                "reason": "no wall-time telemetry receipt",
            },
            "translation_speed": {
                "available": False,
                "reason": "no wall-time telemetry receipt",
            },
            "native_performance": {
                "available": False,
                "reason": "no native benchmark receipt",
            },
        },
    }
    report["integrity"] = content_digest(report)
    return report


__all__ = (
    "DEFERRED_REASONS",
    "FACTORY_REPORT_FORMAT",
    "FACTORY_STATE_BYTE_LIMIT",
    "FACTORY_STATE_FORMAT",
    "INTAKE_DEFERRED_FORMAT",
    "FactoryError",
    "SEMANTIC_CLASS_FORMAT",
    "SOURCE_BATCH_FORMAT",
    "SOURCE_CERTIFICATE_FORMAT",
    "TRANSLATION_RULE_FORMAT",
    "build_report",
    "claim_next",
    "defer_task",
    "factory_certificate_from_x64",
    "ingest_batch",
    "intake_deferred_id",
    "invalidate_completed",
    "make_source_batch",
    "new_factory_state",
    "parse_factory_state",
    "record_verified_rule",
    "record_intake_deferred",
    "resolve_intake_deferred",
    "semantic_class_id",
    "serialize_factory_state",
    "source_certificate_id",
    "translation_rule_id",
    "update_contracts",
    "validate_factory_state",
    "validate_intake_deferred",
    "validate_source_batch",
    "validate_source_certificate",
)
