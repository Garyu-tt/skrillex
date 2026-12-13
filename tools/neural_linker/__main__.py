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
)
from .knowledge import (KnowledgeError, read_store, store_checkpoint_directory,
                        store_lock_path, write_store)


def _summary(task: LinkTask, result, sealed: dict) -> dict:
    entry = sealed["verified"][task.semantic_id]
    return {
        "task_id": task.task_id,
        "semantic_id": task.semantic_id,
        "knowledge_digest": sealed["integrity"],
        "learned_model_digest": PolicyModel.from_store(sealed["model"]).identity,
        "cache_hit": result.cache_hit,
        "proof_gate_candidates": result.proof_gate_candidates,
        "counterexamples": list(result.counterexamples),
        "proof": deepcopy(entry["proof"]),
        "performance": deepcopy(entry["performance"]),
    }


def _seed_experiment(payload: dict, task: LinkTask) -> None:
    payload["experimental"][task.semantic_id] = {
        "state": "experimental",
        "task_id": task.task_id,
        "candidate": bad_experimental_graph(task).as_json(),
    }


def _bootstrap(args: argparse.Namespace) -> dict:
    destination = Path(args.store)
    if destination.exists():
        raise LinkerError("bootstrap refuses to overwrite an existing knowledge store")
    task = load_task(args.task)
    payload = make_initial_payload(train_policy())
    _seed_experiment(payload, task)
    payload, result = learn_task(payload, task)
    sealed = write_store(destination, payload)
    return _summary(task, result, sealed)


def _cycle(args: argparse.Namespace) -> dict:
    destination = Path(args.store)
    task = load_task(args.task)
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
    task = load_task(args.task)
    store = read_store(args.store, CONTRACTS)
    try:
        entry = store["verified"][task.semantic_id]
    except KeyError as error:
        raise LinkerError("knowledge store has no verified entry for this task") from error
    candidate = verify_knowledge_entry(task, entry)
    return {
        "task_id": task.task_id,
        "semantic_id": task.semantic_id,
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
    # C11 translates trigraphs before parsing string literals.
    return json.dumps(value, ensure_ascii=True).replace("?", r"\?")


def _header_text(store: dict, task: LinkTask, graph: Graph) -> str:
    entry = store["verified"][task.semantic_id]
    nodes = "\n".join(_node_initializer(task, graph, node)
                      for node in graph.nodes)
    x86 = ", ".join(f"0x{byte:02x}" for byte in task.x86_bytes)
    registers = ", ".join(str(index) for index in task.input_registers)
    return f"""/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_GENERATED_NEURAL_LINKER_FIXTURE_H
#define SKRILLEX_GENERATED_NEURAL_LINKER_FIXTURE_H

#include "skrillex/neural_linker.h"

/* Generated only from independently re-verified knowledge. */
static const SkrNeuralNode skr_neural_fixture_nodes[] = {{
{nodes}
}};

static const uint8_t skr_neural_fixture_x86[] = {{{x86}}};
static const size_t skr_neural_fixture_x86_size =
    sizeof skr_neural_fixture_x86;
static const char skr_neural_fixture_task_id[] = {_c_literal(task.task_id)};
static const char skr_neural_fixture_source_digest[] =
    {_c_literal(task.source_digest)};
static const char skr_neural_fixture_model_digest[] =
    {_c_literal(entry['learned_model_digest'])};
static const char skr_neural_fixture_knowledge_digest[] =
    {_c_literal(store['integrity'])};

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
    .direct_cost = {entry['proof']['after_instructions']},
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


def _resolve_export_path(path: Path) -> Path:
    try:
        return path.resolve()
    except RuntimeError as error:
        # Python <=3.12 raises RuntimeError for symlink loops.
        raise LinkerError("cannot resolve generated C output or input path") from error


def _reject_input_alias(output: Path, *inputs: Path) -> None:
    """Keep generated output separate from authoritative input files."""
    resolved = _resolve_export_path(output)
    for source in inputs:
        if resolved == _resolve_export_path(source):
            raise LinkerError("generated C output aliases an input file")
        try:
            if output.samefile(source):
                raise LinkerError("generated C output aliases an input file")
        except FileNotFoundError:
            pass


def _reject_checkpoint_output(output: Path, directory: Path) -> None:
    """Do not create or replace paths in the knowledge recovery namespace."""
    roots = (_resolve_export_path(directory),
             _resolve_export_path(directory.parent) / directory.name)
    targets = (_resolve_export_path(output),
               _resolve_export_path(output.parent) / output.name)
    if any(target.is_relative_to(root) for root in roots for target in targets):
        raise LinkerError("generated C output targets the knowledge checkpoint directory")


def _export_c(args: argparse.Namespace) -> dict:
    task = load_task(args.task)
    store = read_store(args.store, CONTRACTS)
    try:
        entry = store["verified"][task.semantic_id]
    except KeyError as error:
        raise LinkerError("knowledge store has no verified entry for this task") from error
    graph = verify_knowledge_entry(task, entry)
    output = Path(args.out)
    _reject_input_alias(output, Path(args.store), Path(args.task),
                        store_lock_path(Path(args.store)))
    _reject_checkpoint_output(output, store_checkpoint_directory(Path(args.store)))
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


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for name, handler in (("bootstrap", _bootstrap), ("cycle", _cycle),
                          ("verify", _verify), ("export-c", _export_c)):
        command = commands.add_parser(name)
        command.add_argument("--store", type=Path, required=True)
        command.add_argument("--task", type=Path, required=True)
        if name == "export-c":
            command.add_argument("--out", type=Path, required=True)
        command.set_defaults(handler=handler)
    benchmark = commands.add_parser("benchmark")
    benchmark.add_argument("--store", type=Path)
    benchmark.set_defaults(handler=_benchmark)
    args = parser.parse_args(argv)
    try:
        result = args.handler(args)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0
    except (KnowledgeError, LinkerError, OSError, UnicodeError, KeyError,
            IndexError, RecursionError, ValueError) as error:
        parser.exit(1, f"neural linker rejected input: {error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
