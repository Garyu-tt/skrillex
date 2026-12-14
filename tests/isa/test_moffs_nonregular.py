# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject non-regular outputs without reading or passing them to another tool."""
import os
from pathlib import Path
import shutil
import subprocess
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify
from test_moffs_oracle import forms


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils required")
class MoffsNonregularTests(unittest.TestCase):
    def exercise(self, create):
        real_run = subprocess.run
        real_open = Path.open
        for fail_at in (1, 2, 79, 80):
            with self.subTest(fail_at=fail_at):
                calls = []
                bad_outputs = []

                def run(args, **kwargs):
                    calls.append(args[0])
                    self.assertLessEqual(len(calls), fail_at, "tool ran after invalid output")
                    result = real_run(args, **kwargs)
                    if len(calls) == fail_at:
                        output = Path(args[-2] if args[0] == "as" else args[-1])
                        output.unlink()
                        create(output)
                        bad_outputs.append(output)
                    return result

                def guarded_open(path, *args, **kwargs):
                    self.assertNotIn(path, bad_outputs, "invalid output was opened")
                    return real_open(path, *args, **kwargs)

                tool = "as" if fail_at % 2 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run), patch.object(Path, "open", guarded_open):
                    with self.assertRaisesRegex(ValueError, tool + " produced no fresh output"):
                        verify(forms())
                self.assertEqual(len(calls), fail_at)
                self.assertEqual(len(bad_outputs), 1)
                self.assertFalse(bad_outputs[0].parent.exists())
        verify(forms())

    def test_directory_output(self):
        self.exercise(lambda path: path.mkdir())

    @unittest.skipUnless(hasattr(os, "mkfifo"), "FIFO support required")
    def test_fifo_output(self):
        self.exercise(os.mkfifo)
