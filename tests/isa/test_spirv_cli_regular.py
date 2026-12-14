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

    def test_cli_catalog_byte_boundary_and_oversize_module_retry(self):
        import contextlib
        import io
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            module = root / "module.spv"
            prefix = b'{"instructions": []}'
            header = struct.pack("<5I", MAGIC, 0x00010600, 0, 1, 0)
            limit = 16 * 1024 * 1024
            exact = prefix + b" " * (limit - len(prefix))
            module.write_bytes(header)

            def run():
                output, errors = io.StringIO(), io.StringIO()
                with contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors):
                    status = main(["--catalog", str(catalog), str(module)])
                return status, output.getvalue(), errors.getvalue()

            def accepted():
                status, output, errors = run()
                self.assertEqual(status, 0, errors)
                self.assertEqual(errors, "")
                self.assertEqual(json.loads(output)["instructions"], [])

            def refused(reason):
                status, output, errors = run()
                self.assertEqual(status, 1, errors)
                self.assertEqual(output, "")
                self.assertIn(reason, errors)

            catalog.write_bytes(exact)
            accepted()
            for oversized in (exact + b" ", b"!" + exact):
                catalog.write_bytes(oversized)
                refused("catalog exceeds the decoder byte limit")
                catalog.write_bytes(exact)
                accepted()
            catalog.write_bytes(prefix)
            with module.open("r+b") as stream:
                stream.truncate(4 * 1024 * 1024 + 1)
            refused("module exceeds the decoder byte limit")
            module.write_bytes(header)
            accepted()
