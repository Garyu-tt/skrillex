# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.isa.spirv_decode import MAGIC, main


class SpirvCliRegularTests(unittest.TestCase):
    def test_nonregular_inputs_and_retry(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            module = root / "module.spv"
            catalog.write_text('{"instructions": []}', encoding="utf-8")
            module.write_bytes(struct.pack("<5I", MAGIC, 0x00010600, 0, 1, 0))

            def run(cat, mod):
                return subprocess.run([sys.executable, "-m", "tools.isa.spirv_decode",
                                       "--catalog", str(cat), str(mod)],
                                      capture_output=True, text=True, timeout=5)

            inputs = [root]
            if hasattr(os, "mkfifo"):
                fifo = root / "fifo"
                os.mkfifo(fifo)
                inputs.append(fifo)
            for path in inputs:
                for cat, mod in ((path, module), (catalog, path)):
                    with self.subTest(path=path, cat=cat):
                        bad = run(cat, mod)
                        self.assertEqual(bad.returncode, 1, bad.stderr)
                        self.assertIn("regular file", bad.stderr)
                        self.assertEqual(bad.stdout, "")
                        good = run(catalog, module)
                        self.assertEqual(good.returncode, 0, good.stderr)
                        self.assertEqual(json.loads(good.stdout)["instructions"], [])

    @unittest.skipUnless(hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"),
                         "requires POSIX FIFO and nonblocking open")
    def test_replacement_at_open_is_refused(self):
        import contextlib
        import io
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            module = root / "module.spv"
            catalog.write_text('{"instructions": []}', encoding="utf-8")
            module.write_bytes(struct.pack("<5I", MAGIC, 0x00010600, 0, 1, 0))
            original_open = os.open
            for target in (catalog, module):
                with self.subTest(target=target):
                    original = target.read_bytes()
                    def replace(path, flags, *args, **kwargs):
                        if Path(path) == target:
                            target.unlink()
                            os.mkfifo(target)
                            self.assertTrue(flags & os.O_NONBLOCK)
                        return original_open(path, flags, *args, **kwargs)
                    output, errors = io.StringIO(), io.StringIO()
                    with patch("tools.isa.spirv_decode.os.open", side_effect=replace), \
                            contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors):
                        self.assertEqual(main(["--catalog", str(catalog), str(module)]), 1)
                    self.assertEqual(output.getvalue(), "")
                    self.assertIn("regular file", errors.getvalue())
                    target.unlink()
                    target.write_bytes(original)


    def test_cli_entrypoints_preserve_framing_and_retry(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, module = root / "catalog.json", root / "module.spv"
            catalog.write_text(json.dumps({"instructions": [
                {"opcode": 7, "id": "spirv:opcode:7", "opname": "OpSynthetic"}
            ]}), encoding="utf-8")
            repo = Path(__file__).resolve().parents[2]
            flags = ["-O"] if sys.flags.optimize else []
            for entry in (["-m", "tools.isa.spirv_decode"],
                          [str(repo / "tools/isa/spirv_decode.py")]):
                for prefix, byte_order in (("<", "little"), (">", "big")):
                    with self.subTest(entry=entry, byte_order=byte_order):
                        words = (MAGIC, 0x00010600, 0xFEDCBA98, 13, 0,
                                 0x00020007, 0xFFFFFFFF, 0x0001FFFF)
                        good = struct.pack(prefix + "8I", *words)
                        def run():
                            return subprocess.run([sys.executable, *flags, *entry,
                                "--catalog", str(catalog), str(module)], cwd=repo,
                                capture_output=True, text=True, timeout=10)
                        for invalid, reason in (
                            (good[:19], "complete five-word header"),
                            (struct.pack(prefix + "8I", *words[:4], 1, *words[5:]), "zero schema"),
                        ):
                            module.write_bytes(invalid)
                            bad = run()
                            self.assertEqual(bad.returncode, 1, bad.stderr)
                            self.assertEqual(bad.stdout, "")
                            self.assertIn(reason, bad.stderr)
                            module.write_bytes(good)
                            result = run()
                            self.assertEqual(result.returncode, 0, result.stderr)
                            self.assertEqual(result.stderr, "")
                            self.assertEqual(json.loads(result.stdout), {
                                "byte_order": byte_order, "version_major": 1,
                                "version_minor": 6, "generator": 0xFEDCBA98,
                                "id_bound": 13, "instructions": [
                                    {"byte_offset": 20, "word_count": 2, "opcode": 7,
                                     "catalog_id": "spirv:opcode:7", "opname": "OpSynthetic",
                                     "operand_words": [0xFFFFFFFF]},
                                    {"byte_offset": 28, "word_count": 1, "opcode": 65535,
                                     "catalog_id": None, "opname": None, "operand_words": []},
                                ]})
