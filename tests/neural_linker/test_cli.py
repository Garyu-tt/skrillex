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

from tools.neural_linker.__main__ import _c_literal, main
from tools.neural_linker.core import LinkerError
from tools.neural_linker.knowledge import read_store


ROOT = Path(__file__).resolve().parents[2]
TASK = ROOT / "tests" / "neural_linker" / "x86-absorption.json"
COMMITTED = ROOT / "models" / "neural_linker" / "bitwise-v2.json"
CERTIFIER = Path(os.environ.get(
    "SKR_NEURAL_SOURCE_CERTIFIER",
    str(ROOT / "build" / "neural-source-certify"),
))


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
                "--source-certifier", str(CERTIFIER),
            ])
            self.assertFalse(first["cache_hit"])
            self.assertGreater(first["proof_gate_candidates"], 0)
            self.assertEqual(first["knowledge_digest"],
                             read_store(COMMITTED)["integrity"])

            restarted = subprocess.run(
                [sys.executable, "-B", "-m", "tools.neural_linker", "cycle",
                 "--store", str(store), "--task", str(TASK),
                 "--source-certifier", str(CERTIFIER)],
                cwd=ROOT, check=True, capture_output=True, text=True,
            )
            second = json.loads(restarted.stdout)
            self.assertTrue(second["cache_hit"])
            self.assertEqual(second["proof_gate_candidates"], 0)

            verified = self.invoke([
                "verify", "--store", str(store), "--task", str(TASK),
                "--source-certifier", str(CERTIFIER),
            ])
            self.assertEqual(verified["proof"]["target_instructions"], 1)
            exported = self.invoke([
                "export-c", "--store", str(store), "--task", str(TASK),
                "--source-certifier", str(CERTIFIER),
                "--out", str(header),
            ])
            self.assertEqual(exported["knowledge_digest"],
                             second["knowledge_digest"])
            source = header.read_text(encoding="utf-8")
            self.assertIn("SKR_NEURAL_NODE_IAND", source)
            self.assertIn(second["knowledge_digest"], source)
            self.assertIn("UINT64_C(0x8)", source)
            self.assertIn("skr_neural_fixture_source_certificate", source)
            self.assertIn("skr_neural_source_verify_x64", (
                ROOT / "tests" / "neural_linker_native.c").read_text(
                    encoding="utf-8"))

    def test_generated_c_literals_escape_and_reject_control_text(self):
        self.assertEqual(_c_literal('safe"quote'), '"safe\\"quote"')
        with self.assertRaises(LinkerError):
            _c_literal('";\n#error KNOWLEDGE_HEADER_INJECTION\n/*')

    def test_mutating_cli_refuses_store_input_and_checkpoint_aliases(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            store = root / "knowledge.json"
            self.invoke([
                "bootstrap", "--store", str(store), "--task", str(TASK),
                "--source-certifier", str(CERTIFIER),
            ])
            before = store.read_bytes()
            for output in (
                    store,
                    next(Path(f"{store}.checkpoints").glob("*.json"))):
                with self.subTest(output=output), \
                        contextlib.redirect_stderr(StringIO()), \
                        self.assertRaises(SystemExit) as rejected:
                    main([
                        "export-c", "--store", str(store),
                        "--task", str(TASK),
                        "--source-certifier", str(CERTIFIER),
                        "--out", str(output),
                    ])
                self.assertEqual(rejected.exception.code, 1)
                self.assertEqual(store.read_bytes(), before)

            task_before = TASK.read_bytes()
            with contextlib.redirect_stderr(StringIO()), \
                    self.assertRaises(SystemExit) as rejected:
                main([
                    "cycle", "--store", str(TASK), "--task", str(TASK),
                    "--source-certifier", str(CERTIFIER),
                ])
            self.assertEqual(rejected.exception.code, 1)
            self.assertEqual(TASK.read_bytes(), task_before)


if __name__ == "__main__":
    unittest.main()
