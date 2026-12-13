# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import json
from pathlib import Path
import unittest

from tools.neural_linker.core import (
    _search,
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
)
from tools.superopt.bitwise import direct_instruction_count, parse_graph


ROOT = Path(__file__).resolve().parents[2]
TASK = ROOT / "tests" / "neural_linker" / "x86-absorption.json"


class LearningTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.task = load_task(TASK)
        cls.model = train_policy()

    def test_real_x86_contract_is_held_out(self):
        self.assertEqual(self.task.x86_bytes.hex(),
                         "4889f84821f04809f84821f0")
        self.assertEqual(self.task.source_truth, 0x88)
        self.assertEqual(self.task.source_cost, 3)
        self.assertIn((3, 0x88), held_out_semantics())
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
            "truth_table": 0x88,
            "rows": 8,
            "before_instructions": 3,
            "after_instructions": 1,
        })
        self.assertEqual(direct_instruction_count(result.candidate), 1)
        self.assertEqual(result.attempts[0]["outcome"], "counterexample")
        self.assertIn(result.attempts[0]["counterexample"],
                      result.counterexamples)
        self.assertGreater(result.model.updates, self.model.updates)
        self.assertNotEqual(result.model.weights, initial_weights)
        entry = payload["verified"][self.task.semantic_id]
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
        task = LinkTask("library.one-input", ("x",), source, 0x2, b"\x90",
                        0, (7,), 0, 64, "x86-logical-result-v1")
        proposal = bad_experimental_graph(task)
        self.assertNotEqual(proposal, source)

    def test_forged_or_stale_verified_entries_fail_closed(self):
        payload, _ = learn_task(make_initial_payload(self.model), self.task)
        entry = payload["verified"][self.task.semantic_id]
        mutations = []
        forged = deepcopy(entry)
        forged["proof"]["truth_table"] ^= 1
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["candidate"]["nodes"][-1][0] = "IOR"
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["contract_digest"] = "0" * 64
        mutations.append(forged)
        forged = deepcopy(entry)
        forged["constraints"]["next_pc"] += 1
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

    def test_arbitrary_bytes_cannot_borrow_the_qualified_graph(self):
        raw = json.loads(TASK.read_text(encoding="utf-8"))
        raw["x86_bytes"] = "90"
        with self.assertRaisesRegex(LinkerError, "qualified x86-64"):
            parse_task(raw)


if __name__ == "__main__":
    unittest.main()
