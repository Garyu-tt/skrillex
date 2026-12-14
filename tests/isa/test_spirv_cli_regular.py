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

    @unittest.skipUnless(os.name == "posix" and hasattr(os, "mkfifo"),
                         "requires POSIX symlinks and FIFO")
    def test_symlink_target_type_and_recovery(self):
        import socket
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            module = root / "module.spv"
            catalog_bytes = b'{"instructions": []}'
            module_bytes = struct.pack("<5I", MAGIC, 0x00010600, 0, 1, 0)
            catalog.write_bytes(catalog_bytes)
            module.write_bytes(module_bytes)
            fifo = root / "fifo"
            os.mkfifo(fifo)
            endpoint = root / "socket"
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as server:
                server.bind(str(endpoint))
                server.listen(1)
                for regular in (catalog, module):
                    alias = root / "input-link"
                    def run():
                        cat = alias if regular == catalog else catalog
                        mod = alias if regular == module else module
                        return subprocess.run([sys.executable, "-m", "tools.isa.spirv_decode",
                                               "--catalog", str(cat), str(mod)],
                                              capture_output=True, text=True, timeout=5)
                    for target in (fifo, root, endpoint, root / "missing"):
                        with self.subTest(input=regular.name, target=target.name):
                            alias.symlink_to(target)
                            bad = run()
                            self.assertEqual(bad.returncode, 1, bad.stderr)
                            self.assertEqual(bad.stdout, "")
                            self.assertIn("SPIR-V decode error:", bad.stderr)
                            self.assertNotIn("Traceback", bad.stderr)
                            if target.exists():
                                self.assertIn("regular file", bad.stderr)
                            self.assertTrue(alias.is_symlink())
                            alias.unlink()
                            alias.symlink_to(regular)
                            good = run()
                            self.assertEqual(good.returncode, 0, good.stderr)
                            self.assertEqual(json.loads(good.stdout)["instructions"], [])
                            self.assertTrue(alias.is_symlink())
                            alias.unlink()
                            self.assertEqual(catalog.read_bytes(), catalog_bytes)
                            self.assertEqual(module.read_bytes(), module_bytes)
