# SPDX-License-Identifier: GPL-3.0-or-later
"""Fresh immediate oracle outputs must not alias another directory entry."""
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import unittest
from unittest.mock import patch

from check_immediate_bytes import verify
from test_immediate_bytes import fixture


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
class ImmediateHardlinkTests(unittest.TestCase):
    def test_aliased_outputs_fail_without_partial_evidence(self):
        real_run = subprocess.run
        for failing_tool in ("as", "objcopy"):
            for case in (1, 28, 63):
                with self.subTest(tool=failing_tool, case=case):
                    calls, paths = [], []

                    def run(command, **kwargs):
                        result = real_run(command, **kwargs)
                        tool = command[0]
                        calls.append(tool)
                        path = Path(command[3] if tool == "as" else command[-1])
                        paths.append(path)
                        if tool == failing_tool and calls.count(tool) == case:
                            # Preserve valid bytes, but replace the output with an alias.
                            backing = path.with_suffix(".backing")
                            path.rename(backing)
                            path.hardlink_to(backing)
                        return result

                    with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                            contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaisesRegex(ValueError, f"{failing_tool} produced a hard-linked output"):
                            verify(fixture())
                    self.assertEqual(calls, ["as", "objcopy"] * (case - 1) +
                                     (["as"] if failing_tool == "as" else ["as", "objcopy"]))
                    self.assertEqual(output.getvalue(), "")
                    self.assertTrue(all(not path.parent.exists() for path in paths))

        # Fresh ordinary files remain valid after both early and late failures.
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(fixture())
        self.assertEqual(len(output.getvalue().splitlines()), 63)
