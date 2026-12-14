# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import io
import shutil
import subprocess
import unittest
from pathlib import Path
from unittest.mock import patch

from check_immediate_bytes import verify
from test_immediate_bytes import fixture


class ImmediateTailTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_every_comparison_rejects_a_corrupted_final_byte(self):
        real_run = subprocess.run
        with contextlib.redirect_stdout(io.StringIO()) as baseline:
            verify(fixture())
        self.assertEqual(len(baseline.getvalue().splitlines()), 28)
        for case in range(1, 29):
            with self.subTest(case=case):
                calls = []

                def run(command, **kwargs):
                    result = real_run(command, **kwargs)
                    if command[0] == "objcopy":
                        raw = Path(command[-1])
                        calls.append(raw)
                        if len(calls) == case:
                            data = raw.read_bytes()
                            self.assertTrue(data)
                            raw.write_bytes(data[:-1] + bytes([data[-1] ^ 0x80]))
                    return result

                with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                        contextlib.redirect_stdout(io.StringIO()) as output:
                    with self.assertRaisesRegex(ValueError, "assembler produced"):
                        verify(fixture())
                self.assertEqual(len(calls), case)
                self.assertEqual(output.getvalue(), "")
                self.assertTrue(all(not path.parent.exists() for path in calls))
