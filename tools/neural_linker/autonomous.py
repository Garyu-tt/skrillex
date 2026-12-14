#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Persistent autonomous scheduler around the authoritative Neural Linker.

The factory ledger decides what to attempt, but never grants execution
authority.  Every completed class is backed by the separately validated and
CAS-published knowledge store.
"""

from __future__ import annotations

from contextlib import contextmanager
from copy import deepcopy
import json
import os
from pathlib import Path
import stat
from tempfile import NamedTemporaryFile
import time
from typing import Iterable

from .core import (
    CONTRACTS,
    LinkTask,
    LinkTaskRequest,
    LinkerError,
    learn_task,
    load_task_request,
    make_initial_payload,
    train_policy,
)
from .factory import (
    FACTORY_STATE_BYTE_LIMIT,
    INTAKE_DEFERRED_FORMAT,
    build_report,
    claim_next,
    defer_task,
    factory_certificate_from_x64,
    ingest_batch,
    intake_deferred_id,
    invalidate_completed,
    make_source_batch,
    new_factory_state,
    parse_factory_state,
    record_verified_rule,
    record_intake_deferred,
    resolve_intake_deferred,
    serialize_factory_state,
    source_certificate_id,
    update_contracts,
)
from .knowledge import content_digest, read_store, write_store
from .source import (
    SOURCE_ADAPTER,
    SOURCE_PROJECTOR,
    SOURCE_USIR_CONTRACT,
    _resolve_certifier,
    probe_x64_source,
)


_FACTORY_LOCK_TIMEOUT_SECONDS = 10.0
_FACTORY_LOCK_POLL_SECONDS = 0.01


def translation_contracts() -> dict[str, str]:
    return {key: CONTRACTS[key] for key in (
        "graph_schema", "verifier", "target_cost", "target_adapter",
        "emitter_abi", "source_adapter", "source_projector",
        "usir_semantics",
    )}


def _factory_certificate(task: LinkTask) -> dict:
    return factory_certificate_from_x64(
        task.x86_bytes, task.certificate,
        source_adapter_contract=SOURCE_ADAPTER,
        source_projector_contract=SOURCE_PROJECTOR,
        usir_contract=SOURCE_USIR_CONTRACT,
    )


def _source_contracts() -> dict[str, str]:
    return {
        "source_adapter": SOURCE_ADAPTER,
        "source_projector": SOURCE_PROJECTOR,
        "usir_semantics": SOURCE_USIR_CONTRACT,
    }


def _intake_identity(request) -> str:
    return content_digest({
        "format": INTAKE_DEFERRED_FORMAT,
        "source": {
            "architecture": "x86-64",
            "bytes": request.x86_bytes.hex(),
            "guest_pc": request.guest_pc,
            "mode": "long-64",
        },
        "source_contracts": _source_contracts(),
    })


def _intake_source_key(request) -> str:
    return content_digest({
        "architecture": "x86-64",
        "bytes": request.x86_bytes.hex(),
        "guest_pc": request.guest_pc,
        "mode": "long-64",
    })


def _request_from_intake(record: dict) -> LinkTaskRequest:
    source = record["source"]
    return LinkTaskRequest(
        record["task_id"], bytes.fromhex(source["bytes"]), source["guest_pc"])


def _intake_deferred_record(request, result: dict) -> dict:
    source_reason = result["reason"]
    incomplete = bool(result["needs_more"]) or source_reason in {
        "partial-input", "incomplete-input", "instruction-limit",
    }
    if source_reason in {"no-inputs", "zero-inputs"}:
        capabilities = ["zero-input-model"]
    elif source_reason == "multiple-outputs":
        capabilities = ["multi-output-semantics"]
    elif incomplete:
        capabilities = ["complete-source-certificate"]
    else:
        capabilities = ["source-adapter-support"]
    record = {
        "format": INTAKE_DEFERRED_FORMAT,
        "task_id": request.task_id,
        "source": {
            "architecture": "x86-64",
            "bytes": request.x86_bytes.hex(),
            "guest_pc": request.guest_pc,
            "mode": "long-64",
        },
        "source_contracts": _source_contracts(),
        "reason": ("certificate_incomplete" if incomplete else
                   "source_unsupported_by_lifter"),
        "source_reason": source_reason,
        "lift_status": result["lift_status"],
        "lift_end": result["lift_end"],
        "bytes_consumed": result["bytes_consumed"],
        "stop_offset": result["stop_offset"],
        "needs_more": result["needs_more"],
        "failing_usir_instruction": result["failing_usir_instruction"],
        "required_capabilities": capabilities,
        "retry_policy": "reprobe-each-factory-cycle",
    }
    if intake_deferred_id(record) != _intake_identity(request):
        raise LinkerError("intake deferred identity disagrees with its source")
    return record


def _task_from_factory_certificate(certificate: dict, certifier: Path) -> LinkTask:
    source = certificate["source"]
    raw = {
        "format": "skrillex.neural-link-task.v2",
        "task_id": f"factory.{source_certificate_id(certificate)[:24]}",
        "source": {
            "architecture": "amd64",
            "mode": "long-flat",
            "x86_bytes": source["bytes"],
            "guest_pc": source["guest_pc"],
        },
    }
    from .core import parse_task
    return parse_task(raw, certifier=certifier)


def _atomic_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with NamedTemporaryFile(mode="wb", dir=path.parent,
                                delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
        temporary = None
        _fsync_directory(path.parent)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def _fsync_directory(path: Path) -> None:
    flags = os.O_RDONLY | getattr(os, "O_DIRECTORY", 0)
    descriptor: int | None = None
    try:
        descriptor = os.open(path, flags)
        os.fsync(descriptor)
    except OSError:
        # Windows and some filesystems do not permit directory fsync.
        pass
    finally:
        if descriptor is not None:
            os.close(descriptor)


def _read_factory(path: Path) -> dict:
    try:
        if not stat.S_ISREG(path.stat().st_mode):
            raise LinkerError("factory state must be a regular file")
        flags = os.O_RDONLY | getattr(os, "O_NONBLOCK", 0) | getattr(os, "O_BINARY", 0)
        descriptor = os.open(path, flags)
        try:
            if not stat.S_ISREG(os.fstat(descriptor).st_mode):
                raise LinkerError("factory state must be a regular file")
            with os.fdopen(descriptor, "rb", closefd=False) as stream:
                data = stream.read(FACTORY_STATE_BYTE_LIMIT + 1)
        finally:
            os.close(descriptor)
    except OSError as error:
        raise LinkerError(f"cannot read factory state: {error}") from error
    if len(data) > FACTORY_STATE_BYTE_LIMIT:
        raise LinkerError("factory state exceeds the input bound")
    return parse_factory_state(data)


def validate_artifact_paths(*, outputs: dict[str, Path],
                            protected: dict[str, Path] | None = None,
                            protected_trees: dict[str, Path] | None = None) -> None:
    """Reject normalized, symlink, or hardlink aliases before any write."""
    protected = {} if protected is None else protected
    protected_trees = {} if protected_trees is None else protected_trees
    paths = {name: Path(path) for name, path in {**outputs, **protected}.items()}
    try:
        resolved = {name: path.resolve(strict=False)
                    for name, path in paths.items()}
        resolved_trees = {name: Path(path).resolve(strict=False)
                          for name, path in protected_trees.items()}
    except (OSError, RuntimeError) as error:
        raise LinkerError(f"cannot resolve artifact path: {error}") from error

    def aliased(left_name: str, right_name: str) -> bool:
        if resolved[left_name] == resolved[right_name]:
            return True
        left = paths[left_name]
        right = paths[right_name]
        if not left.exists() or not right.exists():
            return False
        try:
            return os.path.samefile(left, right)
        except OSError as error:
            raise LinkerError(f"cannot compare artifact paths: {error}") from error

    output_names = tuple(outputs)
    for index, left_name in enumerate(output_names):
        for right_name in output_names[index + 1:]:
            if aliased(left_name, right_name):
                raise LinkerError(
                    f"{left_name} and {right_name} paths must be distinct")
        for right_name in protected:
            if aliased(left_name, right_name):
                raise LinkerError(
                    f"{left_name} output aliases protected {right_name} input")
        output = resolved[left_name]
        for tree_name, tree in resolved_trees.items():
            try:
                output.relative_to(tree)
            except ValueError:
                continue
            raise LinkerError(
                f"{left_name} output is inside protected {tree_name} namespace")
    for protected_name in protected:
        protected_path = resolved[protected_name]
        for tree_name, tree in resolved_trees.items():
            try:
                protected_path.relative_to(tree)
            except ValueError:
                continue
            raise LinkerError(
                f"protected {protected_name} input is inside {tree_name} namespace")


@contextmanager
def _factory_lock(destination: Path):
    """Serialize the complete factory compare-and-swap publication."""
    lock_path = destination.with_name(f"{destination.name}.lock")
    descriptor: int | None = None
    try:
        destination.parent.mkdir(parents=True, exist_ok=True)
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
        raise LinkerError(f"cannot open factory state lock: {error}") from error

    deadline = time.monotonic() + _FACTORY_LOCK_TIMEOUT_SECONDS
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
                raise LinkerError(
                    "factory state is busy with another writer") from error
            time.sleep(_FACTORY_LOCK_POLL_SECONDS)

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
                pass
        finally:
            os.close(descriptor)


def _write_factory(path: Path, state: dict,
                   expected_integrity: str | None) -> None:
    with _factory_lock(path):
        if path.exists():
            current = _read_factory(path)
            if (expected_integrity is None or
                    current["integrity"] != expected_integrity):
                raise LinkerError("factory state changed since it was read")
        elif expected_integrity is not None:
            raise LinkerError("factory state disappeared before publication")
        _atomic_bytes(path, serialize_factory_state(state))


def _knowledge_receipt(store: dict, store_bytes: int) -> dict:
    untrained = sum(entry["performance"]["untrained_proof_gate_candidates"]
                    for entry in store["rules"].values())
    trained = sum(entry["performance"]["trained_proof_gate_candidates"]
                  for entry in store["rules"].values())
    return {
        "format": store["format"],
        "knowledge_digest": store["integrity"],
        "generation": store["generation"],
        "proved_translation_rules": len(store["rules"]),
        "verified_source_bindings": len(store["source_bindings"]),
        "store_bytes": store_bytes,
        "search_efficiency": {
            "untrained_proof_gate_candidates": untrained,
            "trained_proof_gate_candidates": trained,
        },
        "metrics": deepcopy(store["metrics"]),
    }


def _reset_knowledge_for_contracts(stale: dict) -> dict:
    """Start a fail-closed child checkpoint under the current contracts."""
    fresh = make_initial_payload(train_policy())
    generation = stale["generation"]
    fresh["generation"] = generation
    fresh["parent_digest"] = stale["integrity"]
    fresh["model"]["checkpoint_generation"] = generation
    return fresh


def _classes_without_current_authority(state: dict, knowledge: dict) -> list[str]:
    """Find completed scheduler records not backed by the current HEAD."""
    unbound = {item["source_certificate_id"] for item in state["unbound"]}
    missing: list[str] = []
    for semantic_id in state["completed"]:
        record = state["classes"][semantic_id]
        rule_id = record["translation_rule_id"]
        rule = knowledge["rules"].get(rule_id)
        reference = record["verified_reference"]
        if (rule is None or
                content_digest(rule) != reference["verified_entry_digest"]):
            missing.append(semantic_id)
            continue
        for source_id in record["sources"]:
            if source_id in unbound:
                continue
            binding = knowledge["source_bindings"].get(source_id)
            if (binding is None or
                    binding["semantic_class_id"] != semantic_id or
                    binding["translation_rule_id"] != rule_id):
                missing.append(semantic_id)
                break
    return missing


def run_factory_cycle(*, task_paths: Iterable[Path], certifier: Path,
                      knowledge_path: Path, factory_path: Path,
                      report_path: Path) -> dict:
    """Discover, group, synthesize, prove, bind, persist, and report."""
    task_paths = tuple(Path(path) for path in task_paths)
    knowledge_path = Path(knowledge_path)
    factory_path = Path(factory_path)
    report_path = Path(report_path)
    resolved_certifier = _resolve_certifier(certifier)
    validate_artifact_paths(
        outputs={
            "knowledge": knowledge_path,
            "knowledge-lock": knowledge_path.with_name(
                f"{knowledge_path.name}.lock"),
            "factory": factory_path,
            "factory-lock": factory_path.with_name(
                f"{factory_path.name}.lock"),
            "report": report_path,
        },
        protected={
            **{f"task[{index}]": path
               for index, path in enumerate(task_paths)},
            "source-certifier": resolved_certifier,
        },
        protected_trees={
            "knowledge-checkpoints": Path(f"{knowledge_path}.checkpoints"),
        },
    )

    supplied_requests: dict[str, LinkTaskRequest] = {}
    for path in task_paths:
        request = load_task_request(path)
        source_key = _intake_source_key(request)
        if source_key in supplied_requests:
            raise LinkerError("factory input repeats an exact source request")
        supplied_requests[source_key] = request

    contracts = translation_contracts()
    previous_factory_integrity: str | None = None
    migrated_requests: dict[str, LinkTaskRequest] = {}
    if factory_path.exists():
        stored_state = _read_factory(factory_path)
        previous_factory_integrity = stored_state["integrity"]
        source_contract_changed = any(
            stored_state["contracts"].get(key) != contracts[key]
            for key in ("source_adapter", "source_projector", "usir_semantics")
        )
        if source_contract_changed:
            for source_id, item in stored_state["certificates"].items():
                source = item["certificate"]["source"]
                request = LinkTaskRequest(
                    f"factory.{source_id[:24]}",
                    bytes.fromhex(source["bytes"]), source["guest_pc"])
                migrated_requests[_intake_source_key(request)] = request
            for record in stored_state["intake_deferred"].values():
                request = _request_from_intake(record)
                migrated_requests.setdefault(_intake_source_key(request), request)
            state = new_factory_state(contracts)
        else:
            state = update_contracts(stored_state, contracts)
    else:
        state = new_factory_state(contracts)

    requests = dict(migrated_requests)
    requests.update(supplied_requests)
    persisted_ids: dict[str, list[str]] = {}
    for identity, record in state["intake_deferred"].items():
        request = _request_from_intake(record)
        source_key = _intake_source_key(request)
        persisted_ids.setdefault(source_key, []).append(identity)
        requests.setdefault(source_key, request)

    tasks: list[LinkTask] = []
    deferred_records: list[dict] = []
    intake_to_remove: set[str] = set()
    for source_key, request in sorted(requests.items()):
        result = probe_x64_source(
            request.x86_bytes, request.guest_pc, resolved_certifier)
        old_ids = set(persisted_ids.get(source_key, ()))
        if result["status"] == "deferred":
            record = _intake_deferred_record(request, result)
            deferred_records.append(record)
            intake_to_remove.update(old_ids - {intake_deferred_id(record)})
        else:
            tasks.append(LinkTask(
                request.task_id, request.x86_bytes, request.guest_pc,
                deepcopy(result),
            ))
            intake_to_remove.update(old_ids)

    for identity in sorted(intake_to_remove):
        state = resolve_intake_deferred(state, identity)
    for record in sorted(deferred_records, key=intake_deferred_id):
        state = record_intake_deferred(state, record)

    task_by_source = {task.source_certificate_id: task for task in tasks}
    if len(task_by_source) != len(tasks):
        raise LinkerError("factory input repeats an exact source certificate")

    known = set(state["certificates"])
    new_certificates = []
    for task in tasks:
        certificate = _factory_certificate(task)
        identity = source_certificate_id(certificate)
        if identity != task.source_certificate_id:
            raise LinkerError("factory and authoritative source identities disagree")
        if identity not in known:
            new_certificates.append(certificate)
    if new_certificates:
        state = ingest_batch(state, make_source_batch(new_certificates))

    if knowledge_path.exists():
        stored_knowledge = read_store(knowledge_path)
        knowledge_parent: str | None = stored_knowledge["integrity"]
        if stored_knowledge["contracts"] == CONTRACTS:
            knowledge = stored_knowledge
        else:
            knowledge = _reset_knowledge_for_contracts(stored_knowledge)
    else:
        knowledge = make_initial_payload(train_policy())
        knowledge_parent = None

    missing_authority = _classes_without_current_authority(state, knowledge)
    if missing_authority:
        state = invalidate_completed(
            state, missing_authority,
            detail="current knowledge has no authoritative rule or binding",
        )

    synthesized = 0
    reused = 0
    while True:
        state, request = claim_next(state)
        if request is None:
            break
        semantic_id = request["semantic_class_id"]
        class_record = state["classes"][semantic_id]
        class_tasks: list[LinkTask] = []
        for source_id in class_record["sources"]:
            task = task_by_source.get(source_id)
            if task is None:
                certificate = state["certificates"][source_id]["certificate"]
                task = _task_from_factory_certificate(
                    certificate, resolved_certifier)
            fresh_certificate = _factory_certificate(task)
            if (task.source_certificate_id != source_id or
                    fresh_certificate !=
                    state["certificates"][source_id]["certificate"]):
                raise LinkerError(
                    "persisted factory source differs from fresh certification")
            class_tasks.append(task)
        representative_id = class_record["representative"]
        class_tasks.sort(key=lambda item: item.source_certificate_id !=
                         representative_id)
        try:
            representative = class_tasks[0]
            knowledge, result = learn_task(knowledge, representative)
            if not result.cache_hit:
                synthesized += 1
            elif result.semantic_reuse:
                reused += 1
            sealed = write_store(
                knowledge_path, knowledge,
                expected_parent_digest=knowledge_parent,
            )
            knowledge = sealed
            knowledge_parent = sealed["integrity"]
            if request["translation_rule_id"] != representative.translation_rule_id:
                raise LinkerError(
                    "factory and authoritative rule identities disagree")
            entry = knowledge["rules"][representative.translation_rule_id]
            target_cost = entry["proof"]["target_instructions"]
            bound_source_ids = [representative.source_certificate_id]

            for task in class_tasks[1:]:
                if target_cost >= task.source_cost:
                    continue
                knowledge, result = learn_task(knowledge, task)
                if result.semantic_reuse:
                    reused += 1
                bound_source_ids.append(task.source_certificate_id)
                sealed = write_store(
                    knowledge_path, knowledge,
                    expected_parent_digest=knowledge_parent,
                )
                knowledge = sealed
                knowledge_parent = sealed["integrity"]
        except LinkerError as error:
            if "no strictly improving verified candidate" not in str(error):
                raise
            state = defer_task(
                state, semantic_id, reason="no_strict_improvement",
                required_capabilities=["relaxed-cost-policy"],
                retry_on_contract_change=["target_cost"],
            )
            continue
        state = record_verified_rule(
            state, semantic_id,
            knowledge_store_digest=knowledge["integrity"],
            verified_entry_digest=content_digest(entry),
            bound_source_ids=bound_source_ids,
            target_direct_cost=target_cost,
        )

    if "integrity" not in knowledge:
        knowledge = write_store(
            knowledge_path, knowledge,
            expected_parent_digest=knowledge_parent,
        )
        knowledge_parent = knowledge["integrity"]

    # Publish scheduler state after authoritative knowledge. If publication is
    # interrupted, the next run safely recalls the already verified rule.
    _write_factory(factory_path, state, previous_factory_integrity)
    report = build_report(
        state, knowledge_metrics=_knowledge_receipt(
            knowledge, knowledge_path.stat().st_size))
    _atomic_bytes(report_path, json.dumps(
        report, ensure_ascii=False, sort_keys=True,
        separators=(",", ":")).encode("utf-8") + b"\n")
    return {
        "format": "skrillex.neural-factory-cycle-result.v1",
        "factory_state_digest": state["integrity"],
        "knowledge_digest": knowledge["integrity"],
        "source_instances": len(state["certificates"]),
        "semantic_classes": len(state["classes"]),
        "proved_translation_rules": len(state["completed"]),
        "deferred_tasks": (len(state["deferred"]) +
                           len(state["intake_deferred"])),
        "unbound_sources": len(state["unbound"]),
        "synthesized_this_cycle": synthesized,
        "reused_this_cycle": reused,
        "report": str(report_path),
    }


__all__ = (
    "run_factory_cycle", "translation_contracts", "validate_artifact_paths",
)
