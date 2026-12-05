# SPDX-License-Identifier: GPL-3.0-or-later
"""Check nonregular XED inputs before reading, with real POSIX FIFOs."""
from pathlib import Path
import os
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.xed_model import XedFormatError, discover_instruction_files


@unittest.skipUnless(hasattr(os, "mkfifo"), "POSIX FIFO support required")
class FifoInputTests(unittest.TestCase):
    def test_fifo_refused_before_read_and_discovery_recovers(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve() / "xed"
            datafiles = root / "datafiles"
            datafiles.mkdir(parents=True)
            config = datafiles / "files.cfg"
            instruction = datafiles / "mini.txt"
            config.write_text("dec-instructions: mini.txt\n", encoding="utf-8")
            instruction.write_text("{\nICLASS: ADD\n}\n", encoding="utf-8")
            expected = {p: p.read_bytes() for p in (config, instruction)}
            original_read = Path.read_text
            for scope in ("base", "all"):
                for target, diagnostic in (
                    (config, f"XED configuration not found: {config}"),
                    (instruction, f"{config}:1: instruction file not found: mini.txt"),
                ):
                    with self.subTest(scope=scope, target=target.name):
                        saved = root / "saved-input"
                        target.rename(saved)
                        try:
                            os.mkfifo(target)
                            def guarded_read(path, *args, **kwargs):
                                if path == target:
                                    self.fail(f"attempted to read FIFO: {path}")
                                return original_read(path, *args, **kwargs)
                            with patch.object(Path, "read_text", guarded_read):
                                with self.assertRaises(XedFormatError) as caught:
                                    discover_instruction_files(root, scope)
                            self.assertEqual(str(caught.exception), diagnostic)
                            self.assertTrue(target.is_fifo())
                        finally:
                            target.unlink(missing_ok=True)
                            saved.rename(target)
                        for path, data in expected.items():
                            self.assertEqual(path.read_bytes(), data)
                        self.assertEqual(discover_instruction_files(root, scope), [instruction])


if __name__ == "__main__":
    unittest.main()
