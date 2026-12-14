# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject indirect assembler outputs even if their bytes are correct."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify
from test_moffs_oracle import forms


class MoffsOutputPathTests(unittest.TestCase):
    def test_symbolic_output_is_rejected_before_consumption(self):
        real_run = subprocess.run
        with tempfile.TemporaryDirectory() as external:
            target = Path(external) / "indirect"
            probe = Path(external) / "probe"
            try:
                probe.symlink_to(target)
            except (OSError, NotImplementedError):
                self.skipTest("symbolic links unavailable")
            probe.unlink()
            for fail_at in (1, 2, 79, 80):
                with self.subTest(fail_at=fail_at):
                    commands, directories = [], set()

                    def run(args, **kwargs):
                        result = real_run(args, **kwargs)
                        commands.append(args[0])
                        output = Path(args[-2] if args[0] == "as" else args[-1])
                        directories.add(output.parent)
                        if len(commands) == fail_at:
                            target.write_bytes(output.read_bytes())
                            output.unlink()
                            output.symlink_to(target)
                        return result

                    tool = "as" if fail_at % 2 else "objcopy"
                    with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                        with self.assertRaisesRegex(ValueError, f"{tool} produced symbolic output"):
                            verify(forms())
                    self.assertEqual(commands, (["as", "objcopy"] * 40)[:fail_at])
                    self.assertEqual(len(directories), 1)
                    self.assertFalse(next(iter(directories)).exists())
                    self.assertTrue(target.is_file())
            verify(forms())
