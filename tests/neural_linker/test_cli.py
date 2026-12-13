# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
from io import StringIO
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tools.neural_linker.__main__ import _c_literal, _reject_input_alias, main
from tools.neural_linker.core import LinkerError
from tools.neural_linker.knowledge import (read_store, store_checkpoint_directory,
                                            store_lock_path)


ROOT = Path(__file__).resolve().parents[2]
TASK = ROOT / "tests" / "neural_linker" / "x86-absorption.json"
COMMITTED = ROOT / "models" / "neural_linker" / "bitwise-v1.json"


class CliTests(unittest.TestCase):
    def invoke(self, arguments):
        output = StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(main(arguments), 0)
        return json.loads(output.getvalue())

    def test_bootstrap_restart_reuse_verify_and_export(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = root / "knowledge.json"
            header = root / "generated" / "neural_linker_fixture.h"
            first = self.invoke([
                "bootstrap", "--store", str(store), "--task", str(TASK),
            ])
            self.assertFalse(first["cache_hit"])
            self.assertGreater(first["proof_gate_candidates"], 0)
            self.assertEqual(first["knowledge_digest"],
                             read_store(COMMITTED)["integrity"])

            restarted = subprocess.run(
                [sys.executable, "-B", "-m", "tools.neural_linker", "cycle",
                 "--store", str(store), "--task", str(TASK)],
                cwd=ROOT, check=True, capture_output=True, text=True,
            )
            second = json.loads(restarted.stdout)
            self.assertTrue(second["cache_hit"])
            self.assertEqual(second["proof_gate_candidates"], 0)

            verified = self.invoke([
                "verify", "--store", str(store), "--task", str(TASK),
            ])
            self.assertEqual(verified["proof"]["after_instructions"], 1)
            exported = self.invoke([
                "export-c", "--store", str(store), "--task", str(TASK),
                "--out", str(header),
            ])
            self.assertEqual(exported["knowledge_digest"],
                             second["knowledge_digest"])
            source = header.read_text(encoding="utf-8")
            self.assertIn("SKR_NEURAL_NODE_IAND", source)
            self.assertIn(second["knowledge_digest"], source)
            self.assertIn("UINT64_C(0x88)", source)
            self.assertIn("skr_neural_fixture_source_digest", source)

    def test_export_refuses_authoritative_input_paths(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = root / "knowledge.json"
            task = root / "task.json"
            store.write_bytes(COMMITTED.read_bytes())
            task.write_bytes(TASK.read_bytes())
            original_store = store.read_bytes()
            original_task = task.read_bytes()
            (root / "sub").mkdir()
            for output in (store, task, root / "sub" / ".." / store.name):
                with self.subTest(output=output):
                    stdout = StringIO()
                    stderr = StringIO()
                    with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                        with self.assertRaises(SystemExit) as refusal:
                            main(["export-c", "--store", str(store),
                                  "--task", str(task), "--out", str(output)])
                    self.assertEqual(refusal.exception.code, 1)
                    self.assertEqual(stdout.getvalue(), "")
                    self.assertIn("generated C output aliases an input file", stderr.getvalue())
                    self.assertEqual(store.read_bytes(), original_store)
                    self.assertEqual(task.read_bytes(), original_task)
            output = root / "generated.h"
            self.invoke(["export-c", "--store", str(store),
                         "--task", str(task), "--out", str(output)])
            self.assertIn("SKR_NEURAL_NODE_IAND", output.read_text(encoding="utf-8"))
            self.assertEqual(store.read_bytes(), original_store)
            self.assertEqual(task.read_bytes(), original_task)

    def test_export_refuses_knowledge_lock_sidecar(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = root / "knowledge.json"
            store.write_bytes(COMMITTED.read_bytes())
            original = store.read_bytes()
            lock = store_lock_path(store)
            (root / "sub").mkdir()
            for existing in (False, True):
                if existing:
                    lock.write_bytes(b"\0")
                for output in (lock, root / "sub" / ".." / lock.name):
                    with self.subTest(existing=existing, output=output):
                        stdout, stderr = StringIO(), StringIO()
                        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                            with self.assertRaises(SystemExit) as refusal:
                                main(["export-c", "--store", str(store),
                                      "--task", str(TASK), "--out", str(output)])
                        self.assertEqual(refusal.exception.code, 1)
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertIn("generated C output aliases an input file", stderr.getvalue())
                        self.assertEqual(store.read_bytes(), original)
                        self.assertEqual(lock.exists(), existing)
                        if existing:
                            self.assertEqual(lock.read_bytes(), b"\0")
            header = root / "generated.h"
            self.invoke(["export-c", "--store", str(store),
                         "--task", str(TASK), "--out", str(header)])
            self.assertIn("SKR_NEURAL_NODE_IAND", header.read_text(encoding="utf-8"))
            self.assertEqual(lock.read_bytes(), b"\0")

    def test_export_refuses_checkpoint_namespace(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = root / "knowledge.json"
            store.write_bytes(COMMITTED.read_bytes())
            original = store.read_bytes()
            checkpoints = store_checkpoint_directory(store)
            checkpoint = checkpoints / (read_store(store)["integrity"] + ".json")
            (root / "sub").mkdir()
            for existing in (False, True):
                if existing:
                    checkpoints.mkdir()
                    checkpoint.write_bytes(original)
                for output in (checkpoints, checkpoint, checkpoints / "new" / "header.h",
                               root / "sub" / ".." / checkpoints.name / checkpoint.name):
                    with self.subTest(existing=existing, output=output):
                        stdout, stderr = StringIO(), StringIO()
                        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                            with self.assertRaises(SystemExit) as refusal:
                                main(["export-c", "--store", str(store),
                                      "--task", str(TASK), "--out", str(output)])
                        self.assertEqual(refusal.exception.code, 1)
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertIn("generated C output targets the knowledge checkpoint directory",
                                      stderr.getvalue())
                        self.assertEqual(store.read_bytes(), original)
                        self.assertEqual(checkpoints.exists(), existing)
                        if existing:
                            self.assertEqual(list(checkpoints.iterdir()), [checkpoint])
                            self.assertEqual(checkpoint.read_bytes(), original)
            header = root / (checkpoints.name + "-other") / "generated.h"
            self.invoke(["export-c", "--store", str(store),
                         "--task", str(TASK), "--out", str(header)])
            self.assertIn("SKR_NEURAL_NODE_IAND", header.read_text(encoding="utf-8"))
            self.assertEqual(checkpoint.read_bytes(), original)

    def test_export_refuses_checkpoint_symlink_aliases(self):
        for redirected in (False, True):
            with self.subTest(redirected=redirected), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                store = root / "knowledge.json"
                original = COMMITTED.read_bytes()
                store.write_bytes(original)
                checkpoints = store_checkpoint_directory(store)
                real = root / "recovery" if redirected else checkpoints
                real.mkdir()
                checkpoint = real / (read_store(store)["integrity"] + ".json")
                checkpoint.write_bytes(original)
                outside = root / "outside.h"
                outside.write_bytes(b"outside")
                alias = root / "alias"
                leaf = root / "leaf.h"
                outbound = real / "outbound.h"
                try:
                    if redirected:
                        checkpoints.symlink_to(real, target_is_directory=True)
                    alias.symlink_to(checkpoints, target_is_directory=True)
                    leaf.symlink_to(checkpoint)
                    outbound.symlink_to(outside)
                except (OSError, NotImplementedError) as error:
                    self.skipTest(f"symlinks unavailable: {error}")
                before = sorted(item.name for item in real.iterdir())
                for output in (alias, alias / checkpoint.name,
                               alias / "new" / "header.h", leaf,
                               checkpoints / outbound.name, real / outbound.name):
                    with self.subTest(output=output):
                        stdout, stderr = StringIO(), StringIO()
                        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                            with self.assertRaises(SystemExit) as refusal:
                                main(["export-c", "--store", str(store),
                                      "--task", str(TASK), "--out", str(output)])
                        self.assertEqual(refusal.exception.code, 1)
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertIn("generated C output targets the knowledge checkpoint directory",
                                      stderr.getvalue())
                        self.assertEqual(sorted(item.name for item in real.iterdir()), before)
                        self.assertEqual(checkpoint.read_bytes(), original)
                        self.assertEqual(store.read_bytes(), original)
                        self.assertEqual(outside.read_bytes(), b"outside")
                        self.assertTrue(alias.is_symlink())
                        self.assertTrue(leaf.is_symlink())
                        self.assertTrue(outbound.is_symlink())
                        if redirected:
                            self.assertTrue(checkpoints.is_symlink())
                for output in (root / "generated.h",
                               root / (checkpoints.name + "-other") / "generated.h"):
                    self.invoke(["export-c", "--store", str(store),
                                 "--task", str(TASK), "--out", str(output)])
                    self.assertIn("SKR_NEURAL_NODE_IAND", output.read_text(encoding="utf-8"))
                self.assertEqual(checkpoint.read_bytes(), original)
                self.assertEqual(store.read_bytes(), original)
                self.assertEqual(outside.read_bytes(), b"outside")

    def test_export_alias_guard_rejects_hardlink(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "store.json"
            source.write_bytes(b"input")
            alias = root / "alias.h"
            try:
                os.link(source, alias)
            except OSError as error:
                self.skipTest(f"hardlinks unavailable: {error}")
            with self.assertRaisesRegex(LinkerError, "aliases an input file"):
                _reject_input_alias(alias, source)
            self.assertEqual(source.read_bytes(), b"input")

    def test_generated_c_literals_escape_and_reject_control_text(self):
        self.assertEqual(_c_literal('safe"quote'), '"safe\\"quote"')
        with self.assertRaises(LinkerError):
            _c_literal('";\n#error KNOWLEDGE_HEADER_INJECTION\n/*')


if __name__ == "__main__":
    unittest.main()
