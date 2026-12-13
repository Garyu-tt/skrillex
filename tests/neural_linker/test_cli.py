# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
from io import StringIO
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from tools.neural_linker.__main__ import _c_literal, main
from tools.neural_linker.core import LinkerError
from tools.neural_linker.knowledge import read_store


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


    def test_export_refuses_input_aliases_without_mutation(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = root / "knowledge.json"
            task = root / "task.json"
            store_bytes, task_bytes = COMMITTED.read_bytes(), TASK.read_bytes()
            store.write_bytes(store_bytes)
            task.write_bytes(task_bytes)
            nested = root / "nested"
            nested.mkdir()
            for source in (store, task):
                outputs = [source, nested / ".." / source.name]
                # Link creation can be unavailable on Windows or some filesystems.
                for kind in ("symlink", "hardlink"):
                    alias = root / (source.name + "." + kind)
                    try:
                        if kind == "symlink":
                            alias.symlink_to(source)
                        else:
                            alias.hardlink_to(source)
                    except (OSError, NotImplementedError):
                        continue
                    outputs.append(alias)
                for output in outputs:
                    with self.subTest(output=output):
                        error = StringIO()
                        with contextlib.redirect_stderr(error):
                            with self.assertRaises(SystemExit) as refused:
                                main(["export-c", "--store", str(store),
                                      "--task", str(task), "--out", str(output)])
                        self.assertEqual(refused.exception.code, 1)
                        self.assertIn("output aliases a Neural Linker input",
                                      error.getvalue())
                        self.assertEqual(store.read_bytes(), store_bytes)
                        self.assertEqual(task.read_bytes(), task_bytes)
                        self.assertEqual(output.read_bytes(), source.read_bytes())
                # A separate existing output remains supported.
            header = root / "generated.h"
            header.write_text("old header", encoding="utf-8")
            self.invoke(["export-c", "--store", str(store),
                         "--task", str(task), "--out", str(header)])
            self.assertIn("SKR_NEURAL_NODE_IAND", header.read_text(encoding="utf-8"))
            self.assertEqual(store.read_bytes(), store_bytes)
            self.assertEqual(task.read_bytes(), task_bytes)

    def test_generated_c_literals_escape_and_reject_control_text(self):
        self.assertEqual(_c_literal('safe"quote'), '"safe\\"quote"')
        with self.assertRaises(LinkerError):
            _c_literal('";\n#error KNOWLEDGE_HEADER_INJECTION\n/*')


if __name__ == "__main__":
    unittest.main()
