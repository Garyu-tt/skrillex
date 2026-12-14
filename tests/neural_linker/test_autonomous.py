# SPDX-License-Identifier: GPL-3.0-or-later
import json
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import tools.neural_linker.autonomous as autonomous
import tools.neural_linker.factory as factory_module
import tools.neural_linker.source as source_module
from tools.neural_linker.autonomous import (
    _atomic_bytes,
    _write_factory,
    run_factory_cycle,
)
from tools.neural_linker.core import CONTRACTS, LinkerError, load_task
from tools.neural_linker.factory import (
    FactoryError,
    new_factory_state,
    parse_factory_state,
    update_contracts,
)
from tools.neural_linker.knowledge import content_digest, read_store
from tools.neural_linker.source import _resolve_certifier


ROOT = Path(__file__).resolve().parents[2]
CERTIFIER = Path(os.environ.get(
    "SKR_NEURAL_SOURCE_CERTIFIER",
    str(ROOT / "build" / "neural-source-certify"),
))
TASKS = (
    ROOT / "tests" / "neural_linker" / "x86-absorption.json",
    ROOT / "tests" / "neural_linker" / "x86-absorption-rdx.json",
)


def _concurrent_factory_writer(path, state, expected_integrity,
                               barrier, results):
    try:
        barrier.wait(timeout=10)
        _write_factory(Path(path), state, expected_integrity)
        results.put(("published", state["integrity"]))
    except Exception as error:  # Report the child result to the parent test.
        results.put(("rejected", str(error)))


class AutonomousFactoryTests(unittest.TestCase):
    def test_output_paths_cannot_alias_each_other_or_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            base = {
                "task_paths": [TASKS[0]],
                "certifier": CERTIFIER,
                "knowledge_path": root / "knowledge.json",
                "factory_path": root / "factory.json",
                "report_path": root / "report.json",
            }
            for left, right in (
                    ("knowledge_path", "factory_path"),
                    ("knowledge_path", "report_path"),
                    ("factory_path", "report_path")):
                arguments = dict(base)
                arguments[right] = arguments[left]
                with self.subTest(left=left, right=right), \
                        self.assertRaisesRegex(LinkerError, "distinct"):
                    run_factory_cycle(**arguments)

            for reserved in (
                    base["knowledge_path"].with_name(
                        f"{base['knowledge_path'].name}.lock"),
                    base["factory_path"].with_name(
                        f"{base['factory_path'].name}.lock")):
                arguments = dict(base)
                arguments["report_path"] = reserved
                with self.subTest(reserved=reserved), \
                        self.assertRaisesRegex(LinkerError, "distinct"):
                    run_factory_cycle(**arguments)

            task_before = TASKS[0].read_bytes()
            arguments = dict(base)
            arguments["knowledge_path"] = TASKS[0]
            with self.assertRaisesRegex(LinkerError, "protected"):
                run_factory_cycle(**arguments)
            self.assertEqual(TASKS[0].read_bytes(), task_before)

            executable = _resolve_certifier(CERTIFIER)
            executable_before = executable.read_bytes()
            arguments = dict(base)
            arguments["report_path"] = executable
            with self.assertRaisesRegex(LinkerError, "protected"):
                run_factory_cycle(**arguments)
            self.assertEqual(executable.read_bytes(), executable_before)

    def test_report_cannot_overwrite_existing_knowledge_checkpoint(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            knowledge = root / "knowledge.json"
            factory = root / "factory.json"
            report = root / "report.json"
            run_factory_cycle(
                task_paths=[TASKS[0]], certifier=CERTIFIER,
                knowledge_path=knowledge, factory_path=factory,
                report_path=report,
            )
            checkpoints = sorted(Path(f"{knowledge}.checkpoints").glob("*.json"))
            self.assertTrue(checkpoints)
            checkpoint = checkpoints[-1]
            before = checkpoint.read_bytes()
            with self.assertRaisesRegex(LinkerError, "namespace"):
                run_factory_cycle(
                    task_paths=[], certifier=CERTIFIER,
                    knowledge_path=knowledge, factory_path=factory,
                    report_path=checkpoint,
                )
            self.assertEqual(checkpoint.read_bytes(), before)

    def test_existing_hardlink_outputs_are_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            knowledge = root / "knowledge.json"
            report = root / "report.json"
            knowledge.write_text("sentinel", encoding="ascii")
            try:
                os.link(knowledge, report)
            except OSError as error:
                self.skipTest(f"hardlinks unavailable: {error}")
            with self.assertRaisesRegex(LinkerError, "distinct"):
                run_factory_cycle(
                    task_paths=[TASKS[0]], certifier=CERTIFIER,
                    knowledge_path=knowledge,
                    factory_path=root / "factory.json",
                    report_path=report,
                )
            self.assertEqual(knowledge.read_text(encoding="ascii"), "sentinel")

    def test_factory_reader_retains_regular_file_and_size_contract(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "factory.json"
            original = new_factory_state({"verifier": "v1"})
            _write_factory(path, original, None)
            self.assertEqual(autonomous._read_factory(path), original)
            with self.assertRaisesRegex(LinkerError, "regular file"):
                autonomous._read_factory(root)
            with self.assertRaisesRegex(LinkerError, "cannot read factory state"):
                autonomous._read_factory(root / "absent.json")
            with mock.patch.object(autonomous, "FACTORY_STATE_BYTE_LIMIT", 1):
                with self.assertRaisesRegex(LinkerError, "input bound"):
                    autonomous._read_factory(path)
            self.assertEqual(autonomous._read_factory(path), original)

    @unittest.skipUnless(hasattr(os, "mkfifo"), "FIFO unavailable")
    def test_factory_reader_refuses_fifo_without_waiting_for_writer(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "factory.json"
            os.mkfifo(path)
            program = (
                "import sys\n"
                "from pathlib import Path\n"
                "from tools.neural_linker.autonomous import _read_factory\n"
                "from tools.neural_linker.core import LinkerError\n"
                "try:\n"
                "    _read_factory(Path(sys.argv[1]))\n"
                "except LinkerError as error:\n"
                "    if 'regular file' in str(error):\n"
                "        sys.exit(0)\n"
                "    raise\n"
                "sys.exit(1)\n"
            )
            result = subprocess.run(
                [sys.executable, *(["-O"] if sys.flags.optimize else []),
                 "-c", program, str(path)], cwd=ROOT, timeout=5,
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipUnless(hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"),
                         "nonblocking FIFO unavailable")
    def test_factory_reader_checks_opened_descriptor(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "factory.json"
            _write_factory(path, new_factory_state({"verifier": "v1"}), None)
            fifo = root / "replacement"
            os.mkfifo(fifo)
            real_open = os.open

            def replaced(_path, flags):
                self.assertTrue(flags & os.O_NONBLOCK)
                return real_open(fifo, flags)

            with mock.patch.object(autonomous.os, "open", side_effect=replaced):
                with self.assertRaisesRegex(LinkerError, "regular file"):
                    autonomous._read_factory(path)

    def test_oversized_serialization_failure_preserves_factory_head(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "factory.json"
            original = new_factory_state({"verifier": "v1"})
            _write_factory(path, original, None)
            replacement = update_contracts(original, {"verifier": "v2"})
            before = path.read_bytes()
            real_serialize = factory_module.serialize_factory_state

            def reject_as_oversized(state):
                with mock.patch.object(
                        factory_module, "FACTORY_STATE_BYTE_LIMIT", 1):
                    return real_serialize(state)

            with mock.patch(
                    "tools.neural_linker.autonomous.serialize_factory_state",
                    side_effect=reject_as_oversized):
                with self.assertRaisesRegex(FactoryError, "size bound"):
                    _write_factory(path, replacement, original["integrity"])
            self.assertEqual(path.read_bytes(), before)
            self.assertEqual(parse_factory_state(path.read_bytes()), original)

    def test_atomic_publication_fsyncs_directory_after_replace(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            ordering = []
            real_replace = autonomous.os.replace

            def replace(source, destination):
                ordering.append("replace")
                return real_replace(source, destination)

            with mock.patch.object(autonomous.os, "replace",
                                   side_effect=replace), \
                    mock.patch.object(autonomous, "_fsync_directory",
                                      side_effect=lambda _: ordering.append(
                                          "directory-fsync")):
                _atomic_bytes(path, b"durable\n")
            self.assertEqual(ordering, ["replace", "directory-fsync"])
            self.assertEqual(path.read_bytes(), b"durable\n")

    def test_factory_compare_and_swap_rejects_stale_writer(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "factory.json"
            original = new_factory_state({"verifier": "v1"})
            _write_factory(path, original, None)
            observed = parse_factory_state(path.read_bytes())

            replacement = update_contracts(observed, {"verifier": "v2"})
            _write_factory(path, replacement, observed["integrity"])
            with self.assertRaisesRegex(
                    LinkerError, "changed since it was read"):
                _write_factory(path, observed, observed["integrity"])
            self.assertEqual(
                parse_factory_state(path.read_bytes())["integrity"],
                replacement["integrity"],
            )

    def test_concurrent_factory_writers_serialize_check_and_publish(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "factory.json"
            original = new_factory_state({"verifier": "v1"})
            _write_factory(path, original, None)
            left = update_contracts(original, {"verifier": "v2-left"})
            right = update_contracts(original, {"verifier": "v2-right"})

            context = multiprocessing.get_context("spawn")
            barrier = context.Barrier(2)
            results = context.Queue()
            processes = [
                context.Process(
                    target=_concurrent_factory_writer,
                    args=(str(path), state, original["integrity"],
                          barrier, results),
                )
                for state in (left, right)
            ]
            for process in processes:
                process.start()
            for process in processes:
                process.join(timeout=15)
                self.assertFalse(process.is_alive())
                self.assertEqual(process.exitcode, 0)

            outcomes = [results.get(timeout=5) for _ in processes]
            self.assertEqual(
                sum(outcome[0] == "published" for outcome in outcomes), 1)
            self.assertEqual(
                sum("changed since it was read" in outcome[1]
                    for outcome in outcomes), 1)
            winner = parse_factory_state(path.read_bytes())
            self.assertIn(winner["integrity"], {
                left["integrity"], right["integrity"],
            })

    def test_cycle_synthesizes_once_binds_both_and_restarts(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            knowledge_path = root / "knowledge.json"
            factory_path = root / "factory.json"
            report_path = root / "report.json"
            first = run_factory_cycle(
                task_paths=TASKS,
                certifier=CERTIFIER,
                knowledge_path=knowledge_path,
                factory_path=factory_path,
                report_path=report_path,
            )
            self.assertEqual(first["source_instances"], 2)
            self.assertEqual(first["semantic_classes"], 1)
            self.assertEqual(first["proved_translation_rules"], 1)
            self.assertEqual(first["synthesized_this_cycle"], 1)
            self.assertEqual(first["reused_this_cycle"], 1)

            knowledge = read_store(knowledge_path, CONTRACTS)
            self.assertEqual(len(knowledge["rules"]), 1)
            self.assertEqual(len(knowledge["source_bindings"]), 2)
            self.assertEqual(knowledge["metrics"]["semantic_reuses"], 1)
            factory = parse_factory_state(factory_path.read_bytes())
            self.assertEqual(len(factory["completed"]), 1)
            self.assertEqual(len(factory["reused"]), 1)

            report = json.loads(report_path.read_text(encoding="utf-8"))
            integrity = report.pop("integrity")
            self.assertEqual(content_digest(report), integrity)
            report["integrity"] = integrity
            self.assertEqual(
                report["inventory"]["proved_translation_rules"], 1)
            self.assertEqual(
                report["inventory"]["reused_source_instances"], 1)
            self.assertFalse(
                report["authority"]["scheduler_execution_authority"])
            self.assertFalse(report["resources"]["vram"]["available"])
            self.assertTrue(
                report["resources"]["knowledge_store_bytes"]["available"])
            self.assertEqual(
                report["resources"]["knowledge_store_bytes"]["bytes"],
                knowledge_path.stat().st_size)
            self.assertTrue(report["search_efficiency"]["available"])
            self.assertFalse(
                report["resources"]["native_performance"]["available"])

            second = run_factory_cycle(
                task_paths=reversed(TASKS),
                certifier=CERTIFIER,
                knowledge_path=knowledge_path,
                factory_path=factory_path,
                report_path=report_path,
            )
            self.assertEqual(second["factory_state_digest"],
                             first["factory_state_digest"])
            self.assertEqual(second["knowledge_digest"],
                             first["knowledge_digest"])
            self.assertEqual(second["synthesized_this_cycle"], 0)
            self.assertEqual(second["reused_this_cycle"], 0)

    def test_later_equivalent_source_gets_an_authoritative_binding(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            knowledge_path = root / "knowledge.json"
            factory_path = root / "factory.json"
            report_path = root / "report.json"
            common = {
                "certifier": CERTIFIER,
                "knowledge_path": knowledge_path,
                "factory_path": factory_path,
                "report_path": report_path,
            }
            run_factory_cycle(task_paths=[TASKS[0]], **common)
            second = run_factory_cycle(task_paths=[TASKS[1]], **common)

            knowledge = read_store(knowledge_path, CONTRACTS)
            factory = parse_factory_state(factory_path.read_bytes())
            later = load_task(TASKS[1], certifier=CERTIFIER)
            self.assertIn(later.source_certificate_id,
                          knowledge["source_bindings"])
            self.assertEqual(len(knowledge["source_bindings"]), 2)
            self.assertEqual(second["reused_this_cycle"], 1)
            self.assertEqual(len(factory["reused"]), 1)
            self.assertEqual(factory["unbound"], [])

    def test_mixed_batch_persists_defer_and_completes_valid_sibling(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            deferred_path = root / "unsupported.json"
            deferred_path.write_text(json.dumps({
                "format": "skrillex.neural-link-task.v2",
                "task_id": "x86-64.unsupported.nop",
                "source": {
                    "architecture": "amd64",
                    "mode": "long-flat",
                    "x86_bytes": "90",
                    "guest_pc": 0x500000,
                },
            }), encoding="utf-8")
            common = {
                "certifier": CERTIFIER,
                "knowledge_path": root / "knowledge.json",
                "factory_path": root / "factory.json",
                "report_path": root / "report.json",
            }
            first = run_factory_cycle(
                task_paths=[deferred_path, TASKS[0]], **common)
            state = parse_factory_state(common["factory_path"].read_bytes())
            knowledge = read_store(common["knowledge_path"], CONTRACTS)
            self.assertEqual(first["proved_translation_rules"], 1)
            self.assertEqual(first["deferred_tasks"], 1)
            self.assertEqual(len(knowledge["rules"]), 1)
            self.assertEqual(len(state["intake_deferred"]), 1)
            deferred = next(iter(state["intake_deferred"].values()))
            self.assertEqual(deferred["source_reason"], "multiple-outputs")
            self.assertEqual(deferred["required_capabilities"],
                             ["multi-output-semantics"])

            second = run_factory_cycle(task_paths=[], **common)
            restarted = parse_factory_state(common["factory_path"].read_bytes())
            self.assertEqual(second["factory_state_digest"],
                             first["factory_state_digest"])
            self.assertEqual(restarted, state)
            self.assertEqual(second["deferred_tasks"], 1)

    def test_persisted_intake_is_reprobed_and_resolved_without_resubmission(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            common = {
                "certifier": CERTIFIER,
                "knowledge_path": root / "knowledge.json",
                "factory_path": root / "factory.json",
                "report_path": root / "report.json",
            }
            deferred = {
                "format": "skrillex.x64-neural-source-certificate.v1",
                "status": "deferred",
                "reason": "capability-missing",
                "lift_status": "unsupported",
                "lift_end": 4,
                "bytes_consumed": 0,
                "needs_more": 0,
                "stop_offset": 0,
                "failing_usir_instruction": None,
            }
            with mock.patch(
                    "tools.neural_linker.autonomous.probe_x64_source",
                    return_value=deferred):
                first = run_factory_cycle(task_paths=[TASKS[0]], **common)
            self.assertEqual(first["deferred_tasks"], 1)
            self.assertEqual(first["proved_translation_rules"], 0)

            second = run_factory_cycle(task_paths=[], **common)
            state = parse_factory_state(common["factory_path"].read_bytes())
            knowledge = read_store(common["knowledge_path"], CONTRACTS)
            self.assertEqual(second["deferred_tasks"], 0)
            self.assertEqual(second["proved_translation_rules"], 1)
            self.assertEqual(state["intake_deferred"], {})
            self.assertEqual(len(knowledge["rules"]), 1)

    def test_intake_only_contract_migration_publishes_child_checkpoint(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            deferred_path = root / "unsupported.json"
            deferred_path.write_text(json.dumps({
                "format": "skrillex.neural-link-task.v2",
                "task_id": "x86-64.unsupported.nop",
                "source": {
                    "architecture": "amd64",
                    "mode": "long-flat",
                    "x86_bytes": "90",
                    "guest_pc": 0x500000,
                },
            }), encoding="utf-8")
            common = {
                "certifier": CERTIFIER,
                "knowledge_path": root / "knowledge.json",
                "factory_path": root / "factory.json",
                "report_path": root / "report.json",
            }
            run_factory_cycle(task_paths=[deferred_path], **common)
            before = read_store(common["knowledge_path"], CONTRACTS)
            original = CONTRACTS["verifier"]
            CONTRACTS["verifier"] = f"{original}:intake-migration"
            try:
                result = run_factory_cycle(task_paths=[], **common)
                after = read_store(common["knowledge_path"], CONTRACTS)
                state = parse_factory_state(common["factory_path"].read_bytes())
                self.assertEqual(after["parent_digest"], before["integrity"])
                self.assertEqual(after["generation"], before["generation"] + 1)
                self.assertEqual(result["deferred_tasks"], 1)
                self.assertEqual(len(state["intake_deferred"]), 1)
            finally:
                CONTRACTS["verifier"] = original

    def test_already_optimal_source_does_not_block_reducible_equivalent(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            direct_path = root / "direct-and.json"
            direct_path.write_text(json.dumps({
                "format": "skrillex.neural-link-task.v2",
                "task_id": "x86-64.direct-and.r64",
                "source": {
                    "architecture": "amd64",
                    "mode": "long-flat",
                    "x86_bytes": "4821f0",
                    "guest_pc": 0x500000,
                },
            }), encoding="utf-8")
            knowledge_path = root / "knowledge.json"
            factory_path = root / "factory.json"
            report_path = root / "report.json"
            result = run_factory_cycle(
                task_paths=[direct_path, TASKS[0]],
                certifier=CERTIFIER,
                knowledge_path=knowledge_path,
                factory_path=factory_path,
                report_path=report_path,
            )

            reducible = load_task(TASKS[0], certifier=CERTIFIER)
            optimal = load_task(direct_path, certifier=CERTIFIER)
            self.assertEqual(reducible.semantic_class_id,
                             optimal.semantic_class_id)
            knowledge = read_store(knowledge_path, CONTRACTS)
            factory = parse_factory_state(factory_path.read_bytes())
            record = factory["classes"][reducible.semantic_class_id]
            self.assertEqual(record["representative"],
                             reducible.source_certificate_id)
            self.assertEqual(result["proved_translation_rules"], 1)
            self.assertEqual(result["deferred_tasks"], 0)
            self.assertEqual(result["unbound_sources"], 1)
            self.assertIn(reducible.source_certificate_id,
                          knowledge["source_bindings"])
            self.assertNotIn(optimal.source_certificate_id,
                             knowledge["source_bindings"])
            self.assertEqual(factory["unbound"][0]["source_certificate_id"],
                             optimal.source_certificate_id)
            report = json.loads(report_path.read_text(encoding="utf-8"))
            self.assertEqual(
                report["inventory"]["unbound_source_instances"], 1)
            self.assertEqual(report["inventory"]["unbound_by_reason"],
                             {"no_strict_improvement": 1})

    def test_contract_change_resets_authority_and_publishes_child_checkpoint(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            knowledge_path = root / "knowledge.json"
            factory_path = root / "factory.json"
            report_path = root / "report.json"
            common = {
                "task_paths": [TASKS[0]],
                "certifier": CERTIFIER,
                "knowledge_path": knowledge_path,
                "factory_path": factory_path,
                "report_path": report_path,
            }
            run_factory_cycle(**common)
            before = read_store(knowledge_path, CONTRACTS)
            old_rule_ids = set(before["rules"])
            original = CONTRACTS["verifier"]
            CONTRACTS["verifier"] = f"{original}:migration-test"
            try:
                result = run_factory_cycle(**common)
                after = read_store(knowledge_path, CONTRACTS)
                factory = parse_factory_state(factory_path.read_bytes())
                self.assertEqual(after["parent_digest"], before["integrity"])
                self.assertGreater(after["generation"], before["generation"])
                self.assertTrue(old_rule_ids.isdisjoint(after["rules"]))
                self.assertEqual(len(after["rules"]), 1)
                self.assertEqual(len(after["source_bindings"]), 1)
                self.assertEqual(result["proved_translation_rules"], 1)
                reference = factory["classes"][factory["completed"][0]][
                    "verified_reference"]
                self.assertEqual(reference["knowledge_store_digest"],
                                 after["integrity"])
                parent_checkpoint = Path(f"{knowledge_path}.checkpoints") / (
                    f"{before['integrity']}.json")
                self.assertTrue(parent_checkpoint.is_file())
            finally:
                CONTRACTS["verifier"] = original

    def test_empty_contract_migration_publishes_a_child_checkpoint(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            common = {
                "task_paths": [],
                "certifier": CERTIFIER,
                "knowledge_path": root / "knowledge.json",
                "factory_path": root / "factory.json",
                "report_path": root / "report.json",
            }
            run_factory_cycle(**common)
            before = read_store(common["knowledge_path"], CONTRACTS)
            original = CONTRACTS["verifier"]
            CONTRACTS["verifier"] = f"{original}:empty-migration"
            try:
                run_factory_cycle(**common)
                after = read_store(common["knowledge_path"], CONTRACTS)
                self.assertEqual(after["parent_digest"], before["integrity"])
                self.assertEqual(after["generation"], before["generation"] + 1)
                self.assertEqual(after["rules"], {})
                self.assertEqual(after["source_bindings"], {})
            finally:
                CONTRACTS["verifier"] = original

    def test_source_contract_change_recertifies_and_rekeys_persisted_sources(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            common = {
                "task_paths": [TASKS[0]],
                "certifier": CERTIFIER,
                "knowledge_path": root / "knowledge.json",
                "factory_path": root / "factory.json",
                "report_path": root / "report.json",
            }
            run_factory_cycle(**common)
            before_state = parse_factory_state(common["factory_path"].read_bytes())
            old_source_id = next(iter(before_state["certificates"]))
            original_contract = CONTRACTS["source_adapter"]
            next_adapter = f"{source_module.SOURCE_ADAPTER}.migration-test"
            CONTRACTS["source_adapter"] = f"{original_contract}:migration-test"
            try:
                with mock.patch.object(source_module, "SOURCE_ADAPTER", next_adapter), \
                        mock.patch.object(autonomous, "SOURCE_ADAPTER", next_adapter):
                    common["task_paths"] = []
                    run_factory_cycle(**common)
                    after_state = parse_factory_state(
                        common["factory_path"].read_bytes())
                    after_knowledge = read_store(
                        common["knowledge_path"], CONTRACTS)
                self.assertNotIn(old_source_id, after_state["certificates"])
                self.assertNotIn(old_source_id,
                                 after_knowledge["source_bindings"])
                self.assertEqual(len(after_state["certificates"]), 1)
                self.assertEqual(len(after_knowledge["source_bindings"]), 1)
                self.assertEqual(len(after_state["completed"]), 1)
            finally:
                CONTRACTS["source_adapter"] = original_contract


if __name__ == "__main__":
    unittest.main()
