# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.neural_linker.core import LinkerError, LinkTaskRequest, load_task_request


class TaskFileTests(unittest.TestCase):
    def test_byte_limit_and_regular_file(self):
        raw = json.dumps({
            "format": "skrillex.neural-link-task.v2",
            "task_id": "test",
            "source": {"architecture": "amd64", "mode": "long-flat",
                       "x86_bytes": "90", "guest_pc": 0},
        }).encode("utf-8")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            task = root / "task.json"
            task.write_bytes(raw + b" " * (65536 - len(raw)))
            self.assertEqual(load_task_request(task),
                             LinkTaskRequest("test", b"\x90", 0))
            with task.open("ab") as stream:
                stream.write(b" ")
            with self.assertRaisesRegex(LinkerError, "size limit"):
                load_task_request(task)
            with self.assertRaisesRegex(LinkerError, "regular file"):
                load_task_request(root)

    @unittest.skipUnless(hasattr(os, "mkfifo"), "requires POSIX FIFO")
    def test_fifo_and_swapped_descriptor(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fifo = root / "fifo"
            os.mkfifo(fifo)
            # Isolate the check so a regression cannot hang the test suite.
            result = subprocess.run(
                [sys.executable, "-c",
                 "from tools.neural_linker.core import load_task_request, LinkerError; "
                 "import sys\ntry: load_task_request(sys.argv[1])\n"
                 "except LinkerError as e: sys.exit(0 if 'regular file' in str(e) else 2)\n"
                 "sys.exit(1)", str(fifo)],
                cwd=Path(__file__).resolve().parents[2], timeout=10,
                capture_output=True,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            task = root / "task.json"
            task.write_bytes(b"{}")
            opened = []
            real_open = os.open

            def swapped(_path, flags):
                self.assertTrue(flags & os.O_NONBLOCK)
                fd = real_open(fifo, flags | os.O_NONBLOCK)
                opened.append(fd)
                return fd

            with patch("tools.neural_linker.core.os.open", side_effect=swapped):
                with self.assertRaisesRegex(LinkerError, "regular file"):
                    load_task_request(task)
            self.assertEqual(len(opened), 1)
            with self.assertRaises(OSError):
                os.fstat(opened[0])


if __name__ == "__main__":
    unittest.main()
