# SPDX-License-Identifier: GPL-3.0-or-later
import errno
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.isa.spirv_decode import MAGIC, main, read_regular_input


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

    def test_bounded_read_and_descriptor_cleanup(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.bin"
            data = bytes(range(64))
            path.write_bytes(data)
            real_open = os.open
            opened = []

            def track_open(*args, **kwargs):
                fd = real_open(*args, **kwargs)
                opened.append(fd)
                return fd

            def closed():
                self.assertEqual(len(opened), 1)
                fd = opened.pop()
                with self.assertRaises(OSError) as error:
                    os.fstat(fd)
                self.assertEqual(error.exception.errno, errno.EBADF)

            with patch("tools.isa.spirv_decode.os.open", side_effect=track_open):
                for limit in (0, 1, 63, 64, 65):
                    with self.subTest(limit=limit):
                        self.assertEqual(read_regular_input(path, limit), data[:limit + 1])
                        closed()
                for operation in ("fstat", "fdopen"):
                    with self.subTest(operation=operation):
                        with patch("tools.isa.spirv_decode.os." + operation,
                                   side_effect=OSError(errno.EIO, "injected failure")):
                            with self.assertRaises(OSError) as error:
                                read_regular_input(path, 8)
                        self.assertEqual(error.exception.errno, errno.EIO)
                        closed()
                        self.assertEqual(read_regular_input(path, 8), data[:9])
                        closed()
