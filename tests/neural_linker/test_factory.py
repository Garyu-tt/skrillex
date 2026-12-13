# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import unittest

import tools.neural_linker.factory as factory_module
from tools.neural_linker.factory import (
    FactoryError,
    build_report,
    claim_next,
    defer_task,
    ingest_batch,
    make_source_batch,
    new_factory_state,
    parse_factory_state,
    record_verified_rule,
    semantic_class_id,
    serialize_factory_state,
    source_certificate_id,
    translation_rule_id,
    update_contracts,
    validate_factory_state,
    validate_source_batch,
    validate_source_certificate,
)


CONTRACTS = {
    "backend_abi": "skrillex.aarch64-backend.v1:1111",
    "target_adapter": "skrillex.aarch64-bitwise.v1:2222",
    "target_cost": "skrillex.aarch64-direct-cost.v1:3333",
    "verifier": "skrillex.exhaustive-bitwise.v1:4444",
}


def graph_and() -> dict:
    return {
        "format": "skrillex.bitwise-graph.v1",
        "inputs": ["x", "y"],
        "nodes": [
            ["INPUT", "x"],
            ["INPUT", "y"],
            ["IAND", 0, 1],
            ["IOR", 2, 0],
            ["IAND", 3, 1],
        ],
        "output": 4,
    }


def graph_xor() -> dict:
    return {
        "format": "skrillex.bitwise-graph.v1",
        "inputs": ["x", "y"],
        "nodes": [
            ["INPUT", "x"],
            ["INPUT", "y"],
            ["IXOR", 0, 1],
        ],
        "output": 2,
    }


def graph_direct_and() -> dict:
    return {
        "format": "skrillex.bitwise-graph.v1",
        "inputs": ["x", "y"],
        "nodes": [
            ["INPUT", "x"],
            ["INPUT", "y"],
            ["IAND", 0, 1],
        ],
        "output": 2,
    }


def certificate(*, source_hex: str = "4889f84821f04809f84821f0",
                guest_pc: int = 0x400000,
                graph: dict | None = None,
                truth: int = 0x8,
                input_registers: list[int] | None = None,
                output_register: int = 0,
                scheduler_status: str = "candidate",
                source_status: str = "certified",
                deferred_reason: str | None = None,
                retry_contracts: list[str] | None = None,
                bytes_consumed: int | None = None) -> dict:
    graph = deepcopy(graph if graph is not None else graph_and())
    input_registers = list(input_registers or [7, 6])
    if bytes_consumed is None:
        bytes_consumed = len(source_hex) // 2
    return {
        "format": "skrillex.source-certificate.v1",
        "architecture": "x86-64",
        "adapter": {
            "profile": "flat",
            "contract": "skrillex.x64-lifter.v1:aaaaaaaa",
        },
        "usir_contract": "skrillex.usir.v1:bbbbbbbb",
        "source": {
            "bytes": source_hex,
            "guest_pc": guest_pc,
            "mode": "long-64",
            "instruction_count": 4,
        },
        "semantics": {
            "kind": "register-bitwise-v1",
            "width": 64,
            "input_registers": input_registers,
            "output_registers": [output_register],
            "graph": graph,
            "truth_table": truth,
            "effects": {
                "read_registers": sorted(input_registers),
                "written_registers": [output_register],
                "read_flags": [],
                "written_flags": ["CF", "PF", "ZF", "SF", "OF"],
                "undefined_flags": ["AF"],
                "memory": "none",
                "control": "fallthrough",
                "flag_policy": "x86-logical-result-v1",
                "next_pc": guest_pc + len(source_hex) // 2,
            },
            "canonical_usir_digest": "c" * 64,
        },
        "classification": {
            "source_status": source_status,
            "scheduler_status": scheduler_status,
            "verifier_class": ("exhaustive-bitwise-v1"
                               if scheduler_status == "candidate" else None),
            "deferred_reason": deferred_reason,
            "required_capabilities": ([] if scheduler_status == "candidate"
                                      else ["bitvector-verifier"]),
            "retry_on_contract_change": list(retry_contracts or []),
        },
        "evidence": {
            "fresh_lift_verified": source_status == "certified",
            "lift_end": "input-end",
            "bytes_consumed": bytes_consumed,
            "lift_digest": "d" * 64,
        },
    }


class FactoryIdentityTests(unittest.TestCase):
    def test_exact_source_and_normalized_semantic_identity_are_separate(self):
        first = certificate()
        second = certificate(
            source_hex="4889f14821f14809f14821f1",
            guest_pc=0x500000,
            input_registers=[2, 3],
            output_register=1,
        )
        second["semantics"]["graph"]["inputs"] = ["a", "b"]
        second["semantics"]["graph"]["nodes"][0][1] = "a"
        second["semantics"]["graph"]["nodes"][1][1] = "b"

        self.assertNotEqual(source_certificate_id(first),
                            source_certificate_id(second))
        self.assertEqual(semantic_class_id(first), semantic_class_id(second))
        self.assertEqual(
            translation_rule_id(semantic_class_id(first), CONTRACTS),
            translation_rule_id(semantic_class_id(second), CONTRACTS),
        )

    def test_two_sources_need_one_synthesis_then_one_reuse(self):
        first = certificate()
        second = certificate(
            source_hex="4889f14821f14809f14821f1",
            guest_pc=0x500000,
            input_registers=[2, 3],
            output_register=1,
        )
        batch = make_source_batch([second, first])
        state = ingest_batch(new_factory_state(CONTRACTS), batch)
        self.assertEqual(len(state["certificates"]), 2)
        self.assertEqual(len(state["classes"]), 1)
        self.assertEqual(len(state["ready"]), 1)

        state, request = claim_next(state)
        self.assertEqual(request["action"], "synthesize")
        self.assertFalse(request["execution_authority"])
        unchanged, no_request = claim_next(state)
        self.assertEqual(unchanged, state)
        self.assertIsNone(no_request)

        state = record_verified_rule(
            state, request["semantic_class_id"],
            knowledge_store_digest="e" * 64,
            verified_entry_digest="f" * 64,
        )
        self.assertEqual(len(state["completed"]), 1)
        self.assertEqual(len(state["reused"]), 1)
        self.assertFalse(state["reused"][0]["execution_authority"])
        self.assertEqual(
            state["classes"][request["semantic_class_id"]]
            ["verified_reference"]["authority"],
            "external-verified-knowledge",
        )

    def test_source_identity_includes_exact_contract_and_effects(self):
        base = certificate()
        changed_contract = deepcopy(base)
        changed_contract["adapter"]["contract"] += "-next"
        changed_effect = deepcopy(base)
        changed_effect["semantics"]["effects"]["next_pc"] += 1
        self.assertNotEqual(source_certificate_id(base),
                            source_certificate_id(changed_contract))
        self.assertNotEqual(source_certificate_id(base),
                            source_certificate_id(changed_effect))

    def test_max_cost_representative_keeps_already_optimal_source_unbound(self):
        reducible = certificate()
        optimal = certificate(
            source_hex="4821f0", guest_pc=0x500000,
            graph=graph_direct_and(), truth=0x8,
        )
        state = ingest_batch(
            new_factory_state(CONTRACTS),
            make_source_batch([optimal, reducible]),
        )
        state, request = claim_next(state)
        self.assertEqual(request["source_certificate_id"],
                         source_certificate_id(reducible))
        state = record_verified_rule(
            state, request["semantic_class_id"],
            knowledge_store_digest="e" * 64,
            verified_entry_digest="f" * 64,
            bound_source_ids=[source_certificate_id(reducible)],
            target_direct_cost=1,
        )
        self.assertEqual(state["reused"], [])
        self.assertEqual(len(state["unbound"]), 1)
        self.assertEqual(state["unbound"][0]["source_certificate_id"],
                         source_certificate_id(optimal))

    def test_source_addresses_accept_the_full_uint64_range(self):
        source_hex = "4821f0"
        guest_pc = (1 << 64) - 1 - len(source_hex) // 2
        item = certificate(
            source_hex=source_hex, guest_pc=guest_pc,
            graph=graph_direct_and(), truth=0x8,
        )
        checked = validate_source_certificate(item)
        self.assertEqual(checked["source"]["guest_pc"], guest_pc)
        self.assertEqual(
            checked["semantics"]["effects"]["next_pc"], (1 << 64) - 1)


class FactorySchedulerTests(unittest.TestCase):
    def test_deferred_certificate_does_not_block_candidate(self):
        deferred = certificate(
            source_hex="4831f0", graph=graph_xor(), truth=0x6,
            scheduler_status="deferred",
            deferred_reason="target_primitive_missing",
            retry_contracts=["target_adapter"],
        )
        ready = certificate()
        state = ingest_batch(
            new_factory_state(CONTRACTS), make_source_batch([deferred, ready]))
        self.assertEqual(len(state["deferred"]), 1)
        self.assertEqual(len(state["ready"]), 1)
        state, request = claim_next(state)
        self.assertIsNotNone(request)
        self.assertEqual(request["semantic_class_id"], semantic_class_id(ready))
        self.assertEqual(len(state["deferred"]), 1)

    def test_runtime_defer_survives_restart_and_retries_relevant_change(self):
        state = ingest_batch(
            new_factory_state(CONTRACTS), make_source_batch([certificate()]))
        state, request = claim_next(state)
        state = defer_task(
            state, request["semantic_class_id"],
            reason="verifier_capability_missing",
            required_capabilities=["bitvector-verifier"],
            retry_on_contract_change=["verifier"],
        )
        restarted = parse_factory_state(serialize_factory_state(state))
        self.assertEqual(restarted, state)
        self.assertEqual(len(restarted["deferred"]), 1)

        unrelated = dict(CONTRACTS)
        unrelated["report_schema"] = "skrillex.report.v2"
        still_deferred = update_contracts(restarted, unrelated)
        self.assertEqual(len(still_deferred["deferred"]), 1)
        self.assertEqual(len(still_deferred["ready"]), 0)

        relevant = dict(unrelated)
        relevant["verifier"] = "skrillex.bitvector.v2:5555"
        retried = update_contracts(still_deferred, relevant)
        self.assertEqual(len(retried["deferred"]), 0)
        self.assertEqual(len(retried["ready"]), 1)

    def test_completed_rule_is_invalidated_by_contract_change(self):
        state = ingest_batch(
            new_factory_state(CONTRACTS), make_source_batch([certificate()]))
        state, request = claim_next(state)
        state = record_verified_rule(
            state, request["semantic_class_id"],
            knowledge_store_digest="1" * 64,
            verified_entry_digest="2" * 64,
        )
        changed = dict(CONTRACTS)
        changed["backend_abi"] += "-next"
        state = update_contracts(state, changed)
        self.assertEqual(state["completed"], [])
        self.assertEqual(state["reused"], [])
        self.assertEqual(state["ready"], [request["semantic_class_id"]])
        record = state["classes"][request["semantic_class_id"]]
        self.assertIsNone(record["translation_rule_id"])
        self.assertIsNone(record["verified_reference"])


class FactoryValidationAndReportTests(unittest.TestCase):
    def test_partial_lift_cannot_claim_certified_source(self):
        partial = certificate(bytes_consumed=3)
        with self.assertRaisesRegex(FactoryError, "cover every byte"):
            validate_source_certificate(partial)

    def test_duplicate_and_corrupt_batches_fail_closed(self):
        item = certificate()
        with self.assertRaisesRegex(FactoryError, "duplicate"):
            make_source_batch([item, deepcopy(item)])

        batch = make_source_batch([item])
        batch["certificates"][0]["source"]["guest_pc"] += 1
        with self.assertRaisesRegex(FactoryError, "integrity"):
            validate_source_batch(batch)

    def test_state_integrity_rejects_tampering(self):
        state = ingest_batch(
            new_factory_state(CONTRACTS), make_source_batch([certificate()]))
        state["classes"][state["ready"][0]]["attempt_count"] = 99
        with self.assertRaisesRegex(FactoryError, "integrity"):
            validate_factory_state(state)

    def test_event_history_retains_a_bounded_renumbered_tail(self):
        state = new_factory_state(CONTRACTS)
        payload = deepcopy(state)
        del payload["integrity"]
        for index in range(factory_module._MAX_EVENTS + 7):
            factory_module._event(
                payload, "audit", source_id=None, semantic_id=None,
                detail=f"event-{index}",
            )
        retained = factory_module._seal_state(payload)
        validate_factory_state(retained)
        self.assertEqual(len(retained["events"]), factory_module._MAX_EVENTS)
        self.assertEqual(
            [item["sequence"] for item in retained["events"]],
            list(range(factory_module._MAX_EVENTS)),
        )
        self.assertEqual(retained["events"][0]["detail"], "event-7")

    def test_report_is_deterministic_and_honest_about_unavailable_data(self):
        first = certificate()
        second = certificate(
            source_hex="4889f14821f14809f14821f1",
            guest_pc=0x500000,
            input_registers=[2, 3],
            output_register=1,
        )
        state = ingest_batch(
            new_factory_state(CONTRACTS), make_source_batch([first, second]))
        state, request = claim_next(state)
        state = record_verified_rule(
            state, request["semantic_class_id"],
            knowledge_store_digest="3" * 64,
            verified_entry_digest="4" * 64,
        )
        left = build_report(state)
        right = build_report(parse_factory_state(serialize_factory_state(state)))
        self.assertEqual(left, right)
        self.assertEqual(left["inventory"]["source_instances_discovered"], 2)
        self.assertEqual(left["inventory"]["semantic_classes_discovered"], 1)
        self.assertEqual(left["inventory"]["proved_translation_rules"], 1)
        self.assertEqual(left["inventory"]["reused_source_instances"], 1)
        self.assertEqual(left["inventory"]["unbound_by_reason"], {})
        self.assertEqual(left["knowledge_reuse"]["numerator"], 1)
        self.assertEqual(left["knowledge_reuse"]["denominator"], 2)
        self.assertFalse(left["authority"]["scheduler_execution_authority"])
        self.assertFalse(left["resources"]["vram"]["available"])
        self.assertFalse(left["resources"]["native_performance"]["available"])
        self.assertFalse(left["isa_coverage"]["available"])
        self.assertEqual(left["resources"]["scheduler_state_bytes"],
                         len(serialize_factory_state(state)))
        self.assertFalse(left["verified_knowledge_metrics"]["available"])
        self.assertFalse(left["coverage"]["encoding"]["available"])
        self.assertFalse(left["coverage"]["semantics"]["available"])
        self.assertFalse(left["coverage"]["system_behavior"]["available"])
        self.assertFalse(left["coverage"]["confirmed_execution"]["available"])
        self.assertFalse(left["learning_progress"]
                         ["learned_instruction_census"]["available"])
        self.assertFalse(left["learning_progress"]
                         ["learned_encoding_census"]["available"])
        self.assertFalse(left["learning_progress"]
                         ["unknown_semantics_generalization"]["available"])
        self.assertFalse(left["correctness"]
                         ["differential_reference_discrepancies"]["available"])


if __name__ == "__main__":
    unittest.main()
