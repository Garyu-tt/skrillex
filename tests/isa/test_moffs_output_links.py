# SPDX-License-Identifier: GPL-3.0-or-later
"""Require direct regular-file outputs from each MOV moffs tool invocation."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify
from test_moffs_oracle import forms


class MoffsOutputLinksTests(unittest.TestCase):
    def test_symlink_output_refused_even_with_correct_bytes(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "target"
            target.touch()
            try:
                (Path(tmp) / "probe").symlink_to(target)
            except (OSError, NotImplementedError) as exc:
                self.skipTest(f"file symlinks unavailable: {exc}")
        real_run = subprocess.run
        for fail_at in (1, 2, 3, 4):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()

                def run(args, **kwargs):
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        target = output.with_suffix(".saved")
                        output.rename(target)
                        output.symlink_to(target)
                    return result

                tool = "as" if fail_at % 2 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy", "as", "objcopy"][:fail_at])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())

    def test_regular_outputs_still_pass(self):
        verify(forms())
