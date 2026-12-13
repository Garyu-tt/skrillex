# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import json
import os
from pathlib import Path
import unittest

from tools.neural_linker.core import (
    _search,
    CONTRACTS,
    LinkTask,
    LinkerError,
    PolicyModel,
    bad_experimental_graph,
    benchmark_held_out,
    held_out_semantics,
    learn_task,
    load_task,
    make_initial_payload,
    parse_task,
    synthesize_task,
    train_policy,
    untrained_policy,
    verify_knowledge_entry,
    verify_source_binding,
)
from tools.neural_linker.factory import (
    factory_certificate_from_x64,
    semantic_class_id as factory_semantic_class_id,
    source_certificate_id as factory_source_certificate_id,
    translation_rule_id as factory_translation_rule_id,
)
from tools.neural_linker.source import (
    SOURCE_ADAPTER,
    SOURCE_PROJECTOR,
    SOURCE_USIR_CONTRACT,
)
from tools.superopt.bitwise import direct_instruction_count, parse_graph


ROOT = Path(__file__).resolve().parents[2]
TASK = ROOT / "tests" / "neural_linker" / "x86-absorption.json"
REUSE_TASK = ROOT / "tests" / "neural_linker" / "x86-absorption-rdx.json"
CERTIFIER = Path(os.environ.get(
    "SKR_NEURAL_SOURCE_CERTIFIER",
    str(ROOT / "build" / "neural-source-certify"),
))


class LearningTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.task = load_task(TASK, certifier=CERTIFIER)
        cls.reuse_task = load_task(REUSE_TASK, certifier=CERTIFIER)
        cls.model = train_policy()

    def test_real_x86_contract_is_held_out(self):
        self.assertEqual(self.task.x86_bytes.hex(),
                         "4889f84821f04809f84821f0")
        self.assertEqual(self.task.source_truth, 0x8)
        self.assertEqual(self.task.source_cost, 3)
        self.assertEqual(self.task.inputs, ("x", "y"))
        self.assertEqual(self.task.input_registers, (7, 6))
        self.assertIn((2, 0x8), held_out_semantics())
        self.assertEqual(self.model.weights,
                         (1, 0, 0, -1, -2, -10, 1, 15, -15))
        self.assertGreater(self.model.pairs_seen, 0)
        self.assertGreater(self.model.updates, 0)

    def test_training_is_deterministic(self):
        first = self.model
        train_policy.cache_clear()
        second = train_policy()
        self.assertEqual(second, first)

    def test_held_out_policy_reduces_proof_gate_work(self):
        report = benchmark_held_out(self.model)
        self.assertEqual(len(report["cases"]), 12)
        self.assertEqual(report["untrained_proof_gate_candidates"], 1166)
        self.assertEqual(report["trained_proof_gate_candidates"], 66)
        self.assertLess(report["trained_proof_gate_candidates"],
                        report["untrained_proof_gate_candidates"])
        self.assertLess(report["trained_proof_gate_candidates"] * 10,
                        report["untrained_proof_gate_candidates"])
        target = next(case for case in report["cases"]
                      if case["truth_table"] == 0x88)
        self.assertEqual(target["target_instructions"], 1)
        self.assertLess(target["trained_proof_gate_candidates"],
                        target["untrained_proof_gate_candidates"])

    def test_bad_experiment_is_corrected_learned_and_reused(self):
        payload = make_initial_payload(self.model)
        initial_weights = tuple(payload["model"]["weights"])
        payload, result = learn_task(payload, self.task,
                                     bad_experimental_graph(self.task))
        self.assertFalse(result.cache_hit)
        self.assertEqual(result.proof, {
            "truth_table": 0x8,
            "rows": 4,
            "before_instructions": 3,
            "after_instructions": 1,
        })
        self.assertEqual(direct_instruction_count(result.candidate), 1)
        self.assertEqual(result.attempts[0]["outcome"], "counterexample")
        self.assertIn(result.attempts[0]["counterexample"],
                      result.counterexamples)
        self.assertGreater(result.model.updates, self.model.updates)
        self.assertNotEqual(result.model.weights, initial_weights)
        entry = payload["rules"][self.task.translation_rule_id]
        self.assertEqual(verify_knowledge_entry(self.task, entry),
                         result.candidate)

        restarted_model = PolicyModel.from_store(payload["model"])
        payload, reused = learn_task(payload, self.task)
        self.assertTrue(reused.cache_hit)
        self.assertEqual(reused.proof_gate_candidates, 0)
        self.assertEqual(reused.model, restarted_model)
        self.assertEqual(payload["metrics"]["training_runs"], 1)

    def test_untrained_and_trained_find_same_proved_optimum(self):
        baseline = synthesize_task(self.task, untrained_policy())
        trained = synthesize_task(self.task, self.model)
        self.assertEqual(baseline.proof, trained.proof)
        self.assertEqual(baseline.candidate, trained.candidate)
        self.assertLess(trained.proof_gate_candidates,
                        baseline.proof_gate_candidates)

    def test_distinct_source_certificate_reuses_one_semantic_rule(self):
        self.assertNotEqual(self.task.source_certificate_id,
                            self.reuse_task.source_certificate_id)
        self.assertEqual(self.task.semantic_class_id,
                         self.reuse_task.semantic_class_id)
        self.assertEqual(self.task.translation_rule_id,
                         self.reuse_task.translation_rule_id)
        self.assertNotEqual(self.task.output_register,
                            self.reuse_task.output_register)

        payload, first = learn_task(make_initial_payload(self.model), self.task)
        payload, second = learn_task(payload, self.reuse_task)
        self.assertFalse(first.cache_hit)
        self.assertTrue(second.cache_hit)
        self.assertTrue(second.semantic_reuse)
        self.assertEqual(second.proof_gate_candidates, 0)
        self.assertEqual(len(payload["rules"]), 1)
        self.assertEqual(len(payload["source_bindings"]), 2)
        self.assertEqual(payload["metrics"]["semantic_reuses"], 1)
        rule = payload["rules"][self.reuse_task.translation_rule_id]
        binding = payload["source_bindings"][
            self.reuse_task.source_certificate_id]
        self.assertEqual(verify_source_binding(self.reuse_task, binding, rule),
                         second.candidate)

    def test_factory_and_authoritative_linker_share_all_three_identities(self):
        certificate = factory_certificate_from_x64(
            self.task.x86_bytes, self.task.certificate,
            source_adapter_contract=SOURCE_ADAPTER,
            source_projector_contract=SOURCE_PROJECTOR,
            usir_contract=SOURCE_USIR_CONTRACT,
        )
        semantic_id = factory_semantic_class_id(certificate)
        authority = {key: CONTRACTS[key] for key in (
            "graph_schema", "verifier", "target_cost", "target_adapter",
            "emitter_abi",
        )}
        self.assertEqual(factory_source_certificate_id(certificate),
                         self.task.source_certificate_id)
        self.assertEqual(semantic_id, self.task.semantic_class_id)
        self.assertEqual(factory_translation_rule_id(semantic_id, authority),
                         self.task.translation_rule_id)

    def test_search_reaches_zero_operation_leaf_optima(self):
        for truth in (0x00, 0xff, 0xaa, 0xcc, 0xf0):
            with self.subTest(truth=truth):
                result = _search(truth, ("x", "y", "z"), 4,
                                 untrained_policy())
                self.assertEqual(result.proof["after_instructions"], 0)

    def test_bad_experiment_helper_is_total_for_one_input(self):
        source = parse_graph({
            "format": "skrillex.bitwise-dag.v1",
            "inputs": ["x"],
            "nodes": [["INPUT", "x"]],
            "output": 0,
        })
        certificate = deepcopy(self.task.certificate)
        payload = certificate["certificate"]
        payload["graph"] = source.as_json()
        payload["input_count"] = 1
        payload["input_registers"] = [7]
        payload["truth_table"] = 0x2
        payload["direct_cost"] = 0
        payload["effects"]["register_dependencies"] = "00000080"
        task = LinkTask("library.one-input", b"\x90", 0, certificate)
        proposal = bad_experimental_graph(task)
        self.assertNotEqual(proposal, source)

    def test_forged_or_stale_verified_entries_fail_closed(self):
        payload, _ = learn_task(make_initial_payload(self.model), self.task)
        entry = payload["rules"][self.task.translation_rule_id]
        mutations = []
        forged = deepcopy(entry)
        forged["proof"]["truth_table"] ^= 1
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["candidate"]["nodes"][-1][0] = "IOR"
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["authority_contract_digest"] = "0" * 64
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["learned_model_digest"] = \
            '\";\n#error KNOWLEDGE_HEADER_INJECTION\n/*'
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["performance"]["trained_proof_gate_candidates"] += 1
        mutations.append(forged)
        for mutation in mutations:
            with self.subTest(mutation=mutation), self.assertRaises(LinkerError):
                verify_knowledge_entry(self.task, mutation)

    def test_forged_exact_source_binding_fails_closed(self):
        payload, _ = learn_task(make_initial_payload(self.model), self.task)
        rule = payload["rules"][self.task.translation_rule_id]
        binding = deepcopy(payload["source_bindings"][
            self.task.source_certificate_id])
        binding["constraints"]["next_pc"] += 1
        with self.assertRaisesRegex(LinkerError, "fresh certificate"):
            verify_source_binding(self.task, binding, rule)

    def test_arbitrary_bytes_cannot_borrow_a_certified_graph(self):
        raw = json.loads(TASK.read_text(encoding="utf-8"))
        raw["source"]["x86_bytes"] = "90"
        with self.assertRaisesRegex(LinkerError, "deferred"):
            parse_task(raw, certifier=CERTIFIER)

    def test_v1_caller_graph_is_rejected_before_certification(self):
        raw = json.loads(TASK.read_text(encoding="utf-8"))
        raw["format"] = "skrillex.neural-link-task.v1"
        with self.assertRaisesRegex(LinkerError, "unknown link task format"):
            parse_task(raw, certifier=CERTIFIER)


if __name__ == "__main__":
    unittest.main()
