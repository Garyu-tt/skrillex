# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

from tools.neural_linker.core import CONTRACTS, make_initial_payload, train_policy
from tools.neural_linker.knowledge import (
    KnowledgeError,
    StaleKnowledgeError,
    canonical_bytes,
    content_digest,
    read_store,
    seal_store,
    validate_store,
    write_store,
)


class KnowledgeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.payload = make_initial_payload(train_policy())

    def fresh(self):
        return deepcopy(self.payload)

    def test_canonical_digest_ignores_insertion_order(self):
        left = {"z": [3, 2, 1], "a": {"y": 2, "x": 1}}
        right = {"a": {"x": 1, "y": 2}, "z": [3, 2, 1]}
        self.assertEqual(canonical_bytes(left), canonical_bytes(right))
        self.assertEqual(content_digest(left), content_digest(right))

    def test_checkpoint_chain_restart_and_dedup(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            first = write_store(path, self.fresh())
            self.assertEqual(first["generation"], 1)
            self.assertEqual(read_store(path, CONTRACTS), first)
            checkpoint_dir = Path(f"{path}.checkpoints")
            self.assertEqual(len(list(checkpoint_dir.glob("*.json"))), 1)

            payload = deepcopy(first)
            del payload["integrity"]
            payload["metrics"]["cache_hits"] += 1
            second = write_store(path, payload,
                                 expected_parent_digest=first["integrity"])
            self.assertEqual(second["generation"], 2)
            self.assertEqual(second["parent_digest"], first["integrity"])
            self.assertEqual(second["model"]["checkpoint_generation"], 2)
            self.assertEqual(len(list(checkpoint_dir.glob("*.json"))), 2)
            self.assertEqual(read_store(path, CONTRACTS), second)

    def test_checkpoint_collision_read_is_bounded_and_head_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            first = write_store(path, self.fresh())
            before = path.read_bytes()
            checkpoint = Path(f"{path}.checkpoints") / f"{first['integrity']}.json"
            payload = deepcopy(first)
            del payload["integrity"]
            payload["metrics"]["cache_hits"] += 1
            # The valid prefix must not hide trailing bytes. Use a sparse tail.
            with checkpoint.open("ab") as stream:
                stream.write(b"x")
                stream.truncate(len(before) + 2 * 1024 * 1024)
            original_open = Path.open
            sizes = []

            def observed_open(target, *args, **kwargs):
                stream = original_open(target, *args, **kwargs)
                if target != checkpoint:
                    return stream

                class BoundedReader:
                    def __enter__(self):
                        stream.__enter__()
                        return self

                    def __exit__(self, *exc):
                        return stream.__exit__(*exc)

                    def read(self, size=-1):
                        sizes.append(size)
                        if size != len(before) + 1:
                            raise AssertionError("checkpoint read is not bounded")
                        return stream.read(size)

                return BoundedReader()

            with mock.patch.object(Path, "open", observed_open):
                with self.assertRaisesRegex(KnowledgeError, "checkpoint collision"):
                    write_store(path, payload,
                                expected_parent_digest=first["integrity"])
            self.assertEqual(sizes, [len(before) + 1])
            self.assertEqual(path.read_bytes(), before)
            self.assertEqual(len(list(checkpoint.parent.glob("*.json"))), 1)
            self.assertEqual(checkpoint.stat().st_size,
                             len(before) + 2 * 1024 * 1024)

            checkpoint.write_bytes(before)
            second = write_store(path, payload,
                                 expected_parent_digest=first["integrity"])
            self.assertEqual(second["parent_digest"], first["integrity"])
            self.assertEqual(read_store(path, CONTRACTS), second)

    def test_checkpoint_collision_shapes_and_open_failure_preserve_head(self):
        for scenario in ("empty", "truncated", "same_length", "open_error"):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "knowledge.json"
                first = write_store(path, self.fresh())
                before = path.read_bytes()
                checkpoint = Path(f"{path}.checkpoints") / f"{first['integrity']}.json"
                payload = deepcopy(first)
                del payload["integrity"]
                payload["metrics"]["cache_hits"] += 1
                corrupt = {
                    "empty": b"",
                    "truncated": before[:-1],
                    "same_length": bytes([before[0] ^ 1]) + before[1:],
                    "open_error": before,
                }[scenario]
                checkpoint.write_bytes(corrupt)

                original_open = Path.open

                def observed_open(target, *args, **kwargs):
                    if scenario == "open_error" and target == checkpoint:
                        raise OSError("injected checkpoint open failure")
                    return original_open(target, *args, **kwargs)

                diagnostic = ("cannot inspect checkpoint: injected checkpoint open failure"
                              if scenario == "open_error" else "checkpoint collision")
                with mock.patch.object(Path, "open", observed_open):
                    with self.assertRaisesRegex(KnowledgeError, diagnostic):
                        write_store(path, payload,
                                    expected_parent_digest=first["integrity"])
                self.assertEqual(path.read_bytes(), before)
                self.assertEqual(read_store(path, CONTRACTS), first)
                self.assertEqual(checkpoint.read_bytes(), corrupt)
                self.assertEqual(list(checkpoint.parent.glob("*.json")), [checkpoint])

                checkpoint.write_bytes(before)
                second = write_store(path, payload,
                                     expected_parent_digest=first["integrity"])
                self.assertEqual(second["generation"], first["generation"] + 1)
                self.assertEqual(second["parent_digest"], first["integrity"])
                self.assertEqual(read_store(path, CONTRACTS), second)
                self.assertEqual(checkpoint.read_bytes(), before)
                self.assertEqual(len(list(checkpoint.parent.glob("*.json"))), 2)

    def test_update_restores_missing_parent_checkpoint(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            first = write_store(path, self.fresh())
            checkpoint_dir = Path(f"{path}.checkpoints")
            shutil.rmtree(checkpoint_dir)

            payload = deepcopy(first)
            del payload["integrity"]
            payload["metrics"]["cache_hits"] += 1
            second = write_store(
                path, payload, expected_parent_digest=first["integrity"])

            parent = checkpoint_dir / f"{first['integrity']}.json"
            child = checkpoint_dir / f"{second['integrity']}.json"
            self.assertTrue(parent.is_file())
            self.assertTrue(child.is_file())
            self.assertEqual(read_store(parent, CONTRACTS), first)
            self.assertEqual(read_store(child, CONTRACTS), second)

    def test_killed_lock_holder_releases_kernel_lock(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(__file__).resolve().parents[2]
            temporary = Path(directory)
            path = Path(directory) / "knowledge.json"
            ready = temporary / "holder-ready"
            holder_script = temporary / "holder.py"
            holder_script.write_text(
                """\
import sys
import time
from pathlib import Path

sys.path.insert(0, sys.argv[1])
import tools.neural_linker.knowledge as knowledge

with knowledge._store_lock(Path(sys.argv[2])):
    Path(sys.argv[3]).write_text("ready", encoding="ascii")
    while True:
        time.sleep(1.0)
""",
                encoding="utf-8",
            )
            holder = subprocess.Popen(
                [sys.executable, str(holder_script), str(root), str(path),
                 str(ready)],
                cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True,
            )
            deadline = time.monotonic() + 10.0
            while not ready.exists() and holder.poll() is None:
                if time.monotonic() >= deadline:
                    holder.kill()
                    self.fail("lock holder did not acquire the kernel lock")
                time.sleep(0.01)
            self.assertIsNone(holder.poll())
            holder.kill()
            holder.communicate(timeout=10)

            stored = write_store(path, self.fresh())

            self.assertEqual(stored["generation"], 1)
            self.assertTrue(Path(f"{path}.lock").is_file())

    def test_failed_atomic_publish_preserves_previous_head(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            first = write_store(path, self.fresh())
            before = path.read_bytes()
            payload = deepcopy(first)
            del payload["integrity"]
            payload["metrics"]["cache_hits"] += 1
            with mock.patch("tools.neural_linker.knowledge.os.replace",
                            side_effect=OSError("injected publish failure")):
                with self.assertRaises(KnowledgeError):
                    write_store(path, payload,
                                expected_parent_digest=first["integrity"])
            self.assertEqual(path.read_bytes(), before)
            self.assertEqual(read_store(path, CONTRACTS), first)

    def test_tamper_truncation_duplicate_nan_and_stale_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            store = write_store(path, self.fresh())

            tampered = deepcopy(store)
            tampered["model"]["weights"][0] += 1
            with self.assertRaisesRegex(KnowledgeError, "integrity"):
                validate_store(tampered)
            with self.assertRaisesRegex(KnowledgeError, "integrity"):
                seal_store(tampered)

            path.write_bytes(path.read_bytes()[:-7])
            with self.assertRaises(KnowledgeError):
                read_store(path)

            path.write_text('{"format":1,"format":2}', encoding="utf-8")
            with self.assertRaisesRegex(KnowledgeError, "duplicate"):
                read_store(path)

            path.write_text('{"x":NaN}', encoding="utf-8")
            with self.assertRaises(KnowledgeError):
                read_store(path)

            sealed = seal_store(self.fresh())
            stale = deepcopy(CONTRACTS)
            stale["verifier"] += ":changed"
            with self.assertRaises(StaleKnowledgeError):
                validate_store(sealed, stale)

    def test_sealed_mutation_is_not_silently_committed(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            sealed = write_store(path, self.fresh())
            sealed["metrics"]["cache_hits"] += 1
            with self.assertRaisesRegex(KnowledgeError, "integrity"):
                write_store(path, sealed)

    def test_stale_writer_cannot_erase_a_newer_generation(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "knowledge.json"
            first = write_store(path, self.fresh())
            writer_a = deepcopy(first)
            writer_b = deepcopy(first)
            del writer_a["integrity"]
            del writer_b["integrity"]
            writer_a["metrics"]["cache_hits"] = 10
            second = write_store(
                path, writer_a, expected_parent_digest=first["integrity"])
            before = path.read_bytes()

            writer_b["metrics"]["cache_hits"] = 20
            with self.assertRaisesRegex(KnowledgeError, "changed since"):
                write_store(path, writer_b,
                            expected_parent_digest=first["integrity"])
            self.assertEqual(path.read_bytes(), before)
            self.assertEqual(read_store(path, CONTRACTS), second)

    def test_concurrent_processes_serialize_check_and_publish(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(__file__).resolve().parents[2]
            temporary = Path(directory)
            path = temporary / "knowledge.json"
            first = write_store(path, self.fresh())
            worker = temporary / "writer.py"
            ready = temporary / "ready"
            release = temporary / "release"
            worker.write_text(
                """\
import sys
import time
from pathlib import Path

sys.path.insert(0, sys.argv[1])
import tools.neural_linker.knowledge as knowledge

head = Path(sys.argv[2])
expected = sys.argv[3]
cache_hits = int(sys.argv[4])
pause = sys.argv[5] == "pause"
ready = Path(sys.argv[6])
release = Path(sys.argv[7])
payload = knowledge.read_store(head)
del payload["integrity"]
payload["metrics"]["cache_hits"] = cache_hits

if pause:
    original_atomic_replace = knowledge._atomic_replace
    def delayed_head_publish(target, data):
        if Path(target) == head:
            ready.write_text("ready", encoding="ascii")
            deadline = time.monotonic() + 10.0
            while not release.exists():
                if time.monotonic() >= deadline:
                    raise RuntimeError("test release timeout")
                time.sleep(0.01)
        return original_atomic_replace(target, data)
    knowledge._atomic_replace = delayed_head_publish

try:
    stored = knowledge.write_store(
        head, payload, expected_parent_digest=expected)
    print("success:" + stored["integrity"])
except knowledge.KnowledgeError as error:
    print("error:" + str(error))
""",
                encoding="utf-8",
            )
            common = [
                sys.executable, str(worker), str(root), str(path),
                first["integrity"],
            ]
            first_writer = subprocess.Popen(
                common + ["10", "pause", str(ready), str(release)],
                cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True,
            )
            deadline = time.monotonic() + 10.0
            while not ready.exists() and first_writer.poll() is None:
                if time.monotonic() >= deadline:
                    first_writer.kill()
                    self.fail("first writer did not reach the publish barrier")
                time.sleep(0.01)
            self.assertIsNone(first_writer.poll())

            second_writer = subprocess.Popen(
                common + ["20", "run", str(ready), str(release)],
                cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                text=True,
            )
            time.sleep(0.2)
            release.write_text("release", encoding="ascii")
            first_output, first_error = first_writer.communicate(timeout=15)
            second_output, second_error = second_writer.communicate(timeout=15)
            self.assertEqual(first_writer.returncode, 0, first_error)
            self.assertEqual(second_writer.returncode, 0, second_error)
            outcomes = [first_output.strip(), second_output.strip()]
            self.assertEqual(sum(item.startswith("success:")
                                 for item in outcomes), 1, outcomes)
            self.assertEqual(sum("changed since it was read" in item
                                 for item in outcomes), 1, outcomes)
            self.assertEqual(read_store(path, CONTRACTS)["generation"], 2)
            self.assertTrue(Path(f"{path}.lock").is_file())

    def test_metrics_schema_is_exact(self):
        malformed = self.fresh()
        malformed["metrics"] = {}
        with self.assertRaisesRegex(KnowledgeError, "metrics"):
            seal_store(malformed)
        malformed = self.fresh()
        malformed["metrics"]["unexpected"] = 0
        with self.assertRaisesRegex(KnowledgeError, "metrics"):
            seal_store(malformed)

    def test_strict_model_and_entry_bounds(self):
        malformed = self.fresh()
        malformed["model"]["feature_count"] += 1
        with self.assertRaises(KnowledgeError):
            seal_store(malformed)
        malformed = self.fresh()
        malformed["metrics"]["negative"] = -1
        with self.assertRaises(KnowledgeError):
            seal_store(malformed)
        malformed = self.fresh()
        malformed["unknown"] = True
        with self.assertRaises(KnowledgeError):
            seal_store(malformed)


if __name__ == "__main__":
    unittest.main()
