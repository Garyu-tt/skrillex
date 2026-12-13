#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Command-line driver for the bounded autonomous Neural Linker cycle."""

from __future__ import annotations

import argparse
from copy import deepcopy
import json
import os
from pathlib import Path
from tempfile import NamedTemporaryFile

from tools.superopt.bitwise import Graph

from .autonomous import run_factory_cycle, validate_artifact_paths
from .core import (
    CONTRACTS,
    LinkTask,
    LinkerError,
    PolicyModel,
    bad_experimental_graph,
    benchmark_held_out,
    learn_task,
    load_task,
    make_initial_payload,
    train_policy,
    verify_knowledge_entry,
    verify_source_binding,
)
from .factory import FactoryError
from .knowledge import KnowledgeError, read_store, write_store
from .source import _resolve_certifier


def _summary(task: LinkTask, result, sealed: dict) -> dict:
    entry = sealed["rules"][task.translation_rule_id]
    return {
        "task_id": task.task_id,
        "source_certificate_id": task.source_certificate_id,
        "semantic_class_id": task.semantic_class_id,
        "translation_rule_id": task.translation_rule_id,
        "knowledge_digest": sealed["integrity"],
        "learned_model_digest": PolicyModel.from_store(sealed["model"]).identity,
        "cache_hit": result.cache_hit,
        "semantic_reuse": result.semantic_reuse,
        "proof_gate_candidates": result.proof_gate_candidates,
        "counterexamples": list(result.counterexamples),
        "proof": deepcopy(result.proof),
        "performance": deepcopy(entry["performance"]),
    }


def _seed_experiment(payload: dict, task: LinkTask) -> None:
    payload["experimental"][task.translation_rule_id] = {
        "state": "experimental",
        "semantic_class_id": task.semantic_class_id,
        "candidate": bad_experimental_graph(task).as_json(),
    }


def _bootstrap(args: argparse.Namespace) -> dict:
    destination = Path(args.store)
    certifier = _resolve_certifier(args.source_certifier)
    validate_artifact_paths(
        outputs={
            "knowledge": destination,
            "knowledge-lock": destination.with_name(
                f"{destination.name}.lock"),
        },
        protected={
            "task": Path(args.task),
            "source-certifier": certifier,
        },
        protected_trees={
            "knowledge-checkpoints": Path(f"{destination}.checkpoints"),
        },
    )
    if destination.exists():
        raise LinkerError("bootstrap refuses to overwrite an existing knowledge store")
    task = load_task(args.task, certifier=certifier)
    payload = make_initial_payload(train_policy())
    _seed_experiment(payload, task)
    payload, result = learn_task(payload, task)
    sealed = write_store(destination, payload)
    return _summary(task, result, sealed)


def _cycle(args: argparse.Namespace) -> dict:
    destination = Path(args.store)
    certifier = _resolve_certifier(args.source_certifier)
    validate_artifact_paths(
        outputs={
            "knowledge": destination,
            "knowledge-lock": destination.with_name(
                f"{destination.name}.lock"),
        },
        protected={
            "task": Path(args.task),
            "source-certifier": certifier,
        },
        protected_trees={
            "knowledge-checkpoints": Path(f"{destination}.checkpoints"),
        },
    )
    task = load_task(args.task, certifier=certifier)
    if destination.exists():
        payload = read_store(destination, CONTRACTS)
        expected_parent_digest = payload["integrity"]
    else:
        payload = make_initial_payload(train_policy())
        expected_parent_digest = None
    payload, result = learn_task(payload, task)
    sealed = write_store(destination, payload,
                         expected_parent_digest=expected_parent_digest)
    return _summary(task, result, sealed)


def _verify(args: argparse.Namespace) -> dict:
    task = load_task(args.task, certifier=args.source_certifier)
    store = read_store(args.store, CONTRACTS)
    try:
        entry = store["rules"][task.translation_rule_id]
        binding = store["source_bindings"][task.source_certificate_id]
    except KeyError as error:
        raise LinkerError("knowledge store has no verified entry for this task") from error
    candidate = verify_source_binding(task, binding, entry)
    return {
        "task_id": task.task_id,
        "source_certificate_id": task.source_certificate_id,
        "semantic_class_id": task.semantic_class_id,
        "translation_rule_id": task.translation_rule_id,
        "knowledge_digest": store["integrity"],
        "candidate_id": entry["candidate_id"],
        "candidate": candidate.as_json(),
        "proof": deepcopy(entry["proof"]),
    }


_NODE_OPCODE = {
    "INPUT": "SKR_NEURAL_NODE_INPUT",
    "CONST_ZERO": "SKR_NEURAL_NODE_CONST_ZERO",
    "CONST_ONES": "SKR_NEURAL_NODE_CONST_ONES",
    "IAND": "SKR_NEURAL_NODE_IAND",
    "IOR": "SKR_NEURAL_NODE_IOR",
    "IXOR": "SKR_NEURAL_NODE_IXOR",
}


def _node_initializer(task: LinkTask, graph: Graph,
                      node: tuple[int | str, ...]) -> str:
    opcode = node[0]
    if opcode == "INPUT":
        first = task.inputs.index(str(node[1]))
        return f"    {{{_NODE_OPCODE['INPUT']}, {first}, 0, 0}},"
    if opcode == "CONST":
        name = "CONST_ONES" if node[1] == "ones" else "CONST_ZERO"
        return f"    {{{_NODE_OPCODE[name]}, 0, 0, 0}},"
    return (f"    {{{_NODE_OPCODE[str(opcode)]}, {int(node[1])}, "
            f"{int(node[2])}, 0}},")


def _c_literal(value: object) -> str:
    """Encode a bounded printable ASCII value as a defensive C literal."""
    if (not isinstance(value, str) or not value or len(value) > 256 or
            any(ord(character) < 0x20 or ord(character) > 0x7e
                for character in value)):
        raise LinkerError("generated C metadata is not bounded printable ASCII")
    return json.dumps(value, ensure_ascii=True)


def _header_text(store: dict, task: LinkTask, graph: Graph) -> str:
    entry = store["rules"][task.translation_rule_id]
    nodes = "\n".join(_node_initializer(task, graph, node)
                      for node in graph.nodes)
    source_graph = task.source
    source_nodes = "\n".join(
        _node_initializer(task, source_graph, node) for node in source_graph.nodes)
    x86 = ", ".join(f"0x{byte:02x}" for byte in task.x86_bytes)
    registers = ", ".join(str(index) for index in task.input_registers)
    certificate = task.certificate_payload
    source_digest = ", ".join(
        f"0x{int(certificate['source_sha256'][index:index + 2], 16):02x}"
        for index in range(0, 64, 2))
    usir_digest = ", ".join(
        f"0x{int(certificate['usir_sha256'][index:index + 2], 16):02x}"
        for index in range(0, 64, 2))
    effects = certificate["effects"]
    return f"""/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_GENERATED_NEURAL_LINKER_FIXTURE_H
#define SKRILLEX_GENERATED_NEURAL_LINKER_FIXTURE_H

#include "skrillex/neural_source.h"

/* Generated only from independently re-verified knowledge. */
static const SkrNeuralNode skr_neural_fixture_nodes[] = {{
{nodes}
}};

static const uint8_t skr_neural_fixture_x86[] = {{{x86}}};
static const size_t skr_neural_fixture_x86_size =
    sizeof skr_neural_fixture_x86;
static const char skr_neural_fixture_task_id[] = {_c_literal(task.task_id)};
static const char skr_neural_fixture_source_certificate_id[] =
    {_c_literal(task.source_certificate_id)};
static const char skr_neural_fixture_semantic_class_id[] =
    {_c_literal(task.semantic_class_id)};
static const char skr_neural_fixture_translation_rule_id[] =
    {_c_literal(task.translation_rule_id)};
static const char skr_neural_fixture_model_digest[] =
    {_c_literal(entry['learned_model_digest'])};
static const char skr_neural_fixture_knowledge_digest[] =
    {_c_literal(store['integrity'])};

static const SkrNeuralSourceCertificate skr_neural_fixture_source_certificate = {{
    .abi_version = SKR_NEURAL_SOURCE_ABI_VERSION,
    .source_byte_count = {certificate['source_byte_count']},
    .source_digest = {{{source_digest}}},
    .usir_digest = {{{usir_digest}}},
    .guest_pc = UINT64_C(0x{task.guest_pc:x}),
    .next_pc = UINT64_C(0x{task.next_pc:x}),
    .truth_table = UINT64_C(0x{task.source_truth:x}),
    .direct_cost = {task.source_cost},
    .source_instruction_count = {certificate['source_instruction_count']},
    .usir_instruction_count = {certificate['usir_instruction_count']},
    .node_count = {len(source_graph.nodes)},
    .input_count = {len(task.inputs)},
    .output_node = {source_graph.output},
    .input_registers = {{{registers}}},
    .output_register = {task.output_register},
    .width = {task.width},
    .flag_policy = SKR_NEURAL_FLAGS_X86_LOGICAL,
    .register_dependency_mask = UINT32_C(0x{effects['register_dependencies']}),
    .register_effect_mask = UINT32_C(0x{effects['register_writes']}),
    .flag_dependency_mask = UINT16_C(0x{effects['flag_dependencies']}),
    .flag_effect_mask = UINT16_C(0x{effects['flag_writes']}),
    .flag_undefined_mask = UINT16_C(0x{effects['flag_undefined']}),
    .nodes = {{
{source_nodes}
    }},
}};

static const SkrNeuralRecipe skr_neural_fixture_recipe = {{
    .abi_version = SKR_NEURAL_RECIPE_ABI_VERSION,
    .node_count = {len(graph.nodes)},
    .input_count = {len(task.inputs)},
    .output_node = {graph.output},
    .input_registers = {{{registers}}},
    .output_register = {task.output_register},
    .width = {task.width},
    .flag_policy = SKR_NEURAL_FLAGS_X86_LOGICAL,
    .reserved0 = 0,
    .truth_table = UINT64_C(0x{task.source_truth:x}),
    .direct_cost = {entry['proof']['target_instructions']},
    .reserved1 = 0,
    .next_pc = UINT64_C(0x{task.next_pc:x}),
    .nodes = skr_neural_fixture_nodes,
}};

#endif
"""


def _atomic_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n",
                                dir=path.parent, delete=False) as output:
            temporary = Path(output.name)
            output.write(text)
            output.flush()
            os.fsync(output.fileno())
        os.replace(temporary, path)
        temporary = None
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def _export_c(args: argparse.Namespace) -> dict:
    output = Path(args.out)
    certifier = _resolve_certifier(args.source_certifier)
    validate_artifact_paths(
        outputs={"generated-header": output},
        protected={
            "knowledge": Path(args.store),
            "task": Path(args.task),
            "source-certifier": certifier,
            "knowledge-lock": Path(args.store).with_name(
                f"{Path(args.store).name}.lock"),
        },
        protected_trees={
            "knowledge-checkpoints": Path(f"{Path(args.store)}.checkpoints"),
        },
    )
    task = load_task(args.task, certifier=certifier)
    store = read_store(args.store, CONTRACTS)
    try:
        entry = store["rules"][task.translation_rule_id]
        binding = store["source_bindings"][task.source_certificate_id]
    except KeyError as error:
        raise LinkerError("knowledge store has no verified entry for this task") from error
    graph = verify_source_binding(task, binding, entry)
    _atomic_text(output, _header_text(store, task, graph))
    return {
        "task_id": task.task_id,
        "knowledge_digest": store["integrity"],
        "candidate_id": entry["candidate_id"],
        "output": str(output),
    }


def _benchmark(args: argparse.Namespace) -> dict:
    if args.store:
        store = read_store(args.store, CONTRACTS)
        model = PolicyModel.from_store(store["model"])
    else:
        model = train_policy()
    benchmark = benchmark_held_out(model)
    if benchmark["trained_proof_gate_candidates"] >= benchmark[
            "untrained_proof_gate_candidates"]:
        raise LinkerError("trained policy did not improve held-out search effort")
    return benchmark


def _factory_cycle(args: argparse.Namespace) -> dict:
    return run_factory_cycle(
        task_paths=args.task,
        certifier=args.source_certifier,
        knowledge_path=args.store,
        factory_path=args.factory_state,
        report_path=args.report,
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for name, handler in (("bootstrap", _bootstrap), ("cycle", _cycle),
                          ("verify", _verify), ("export-c", _export_c)):
        command = commands.add_parser(name)
        command.add_argument("--store", type=Path, required=True)
        command.add_argument("--task", type=Path, required=True)
        command.add_argument("--source-certifier", type=Path, required=True)
        if name == "export-c":
            command.add_argument("--out", type=Path, required=True)
        command.set_defaults(handler=handler)
    benchmark = commands.add_parser("benchmark")
    benchmark.add_argument("--store", type=Path)
    benchmark.set_defaults(handler=_benchmark)
    factory = commands.add_parser("factory-cycle")
    factory.add_argument("--store", type=Path, required=True)
    factory.add_argument("--factory-state", type=Path, required=True)
    factory.add_argument("--report", type=Path, required=True)
    factory.add_argument("--source-certifier", type=Path, required=True)
    factory.add_argument("--task", type=Path, action="append", default=[])
    factory.set_defaults(handler=_factory_cycle)
    args = parser.parse_args(argv)
    try:
        result = args.handler(args)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0
    except (FactoryError, KnowledgeError, LinkerError, OSError, UnicodeError, KeyError,
            IndexError, RecursionError, ValueError) as error:
        parser.exit(1, f"neural linker rejected input: {error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
