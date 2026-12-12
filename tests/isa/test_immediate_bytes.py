# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import copy
import io
import shutil
import unittest
from pathlib import Path
import subprocess
import sys
from unittest.mock import patch

from check_immediate_bytes import verify


def fixture():
    def pattern(*widths, opcode=None):
        result = {"explicit_immediate_reads": [
            {"slot": slot, "bits_by_operand_size": dict(zip(("16", "32", "64"), width))}
            for slot, width in enumerate(widths)]}
        if opcode is not None:
            result["literal_bytes"] = [opcode]
        return result

    return [
        {"id": "xed:ddb3af822c76b8b42791b6e0", "patterns": [pattern((16, 16, 16), (8, 8, 8))]},
        {"id": "xed:f2dfcdd356a9c8ae6853a054", "patterns": [pattern((8, 8, 8))]},
        *[{"id": identity, "patterns": [pattern((8, 8, 8), (8, 8, 8), opcode="0X78"),
                                        pattern(opcode="0X79")]}
          for identity in ("xed:42e563b4bc23173c0de8b984", "xed:09604643ad8f89f0062cf2df")],
        {"id": "xed:3eca9bc104bb2460c15e4586", "patterns": [pattern((16, 32, 32))]},
        {"id": "xed:ebf56a9239ada55dd87525e9", "patterns": [pattern((16, 32, 64))]},
    ]


class ImmediateOracleTests(unittest.TestCase):
    def test_duplicate_ids_are_rejected_before_assembly(self):
        forms = fixture()
        with self.assertRaisesRegex(ValueError, "duplicate catalog form ID"):
            verify(forms + [copy.deepcopy(forms[0])])

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_valid_catalog_and_noninteger_slots(self):
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(fixture())
        self.assertEqual(len(output.getvalue().splitlines()), 28)
        for slot, invalid in ((0, False), (1, True), (0, 0.0), (1, 1.0)):
            with self.subTest(slot=slot, invalid=invalid):
                forms = fixture()
                forms[0]["patterns"][0]["explicit_immediate_reads"][slot]["slot"] = invalid
                with self.assertRaisesRegex(ValueError, "wrong immediate slots"):
                    verify(forms)

    def test_tool_timeout_aborts_and_cleans_outputs(self):
        for failing_tool in ("as", "objcopy"):
            with self.subTest(tool=failing_tool):
                paths, calls = [], []

                def run(command, **kwargs):
                    calls.append(command[0])
                    self.assertEqual(kwargs.get("timeout"), 15)
                    self.assertIs(kwargs.get("check"), True)
                    path = Path(command[3] if command[0] == "as" else command[-1])
                    paths.append(path)
                    path.write_bytes(b"partial")
                    if command[0] == failing_tool:
                        raise subprocess.TimeoutExpired(command, kwargs["timeout"])

                with patch("check_immediate_bytes.subprocess.run", side_effect=run):
                    with contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaises(subprocess.TimeoutExpired):
                            verify(fixture())
                self.assertEqual(calls, ["as"] if failing_tool == "as" else ["as", "objcopy"])
                self.assertEqual(output.getvalue(), "")
                self.assertTrue(paths)
                self.assertTrue(all(not path.parent.exists() for path in paths))

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_nonzero_tool_exit_after_success_aborts_and_cleans_outputs(self):
        real_run = subprocess.run
        for failing_tool in ("as", "objcopy"):
            with self.subTest(tool=failing_tool):
                calls, paths = [], []

                def run(command, **kwargs):
                    tool = command[0]
                    calls.append(tool)
                    path = Path(command[3] if tool == "as" else command[-1])
                    paths.append(path)
                    if tool == failing_tool and calls.count(tool) == 2:
                        path.write_bytes(b"partial")
                        return real_run([sys.executable, "-c", "raise SystemExit(7)"], **kwargs)
                    return real_run(command, **kwargs)

                with patch("check_immediate_bytes.subprocess.run", side_effect=run):
                    with contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaises(subprocess.CalledProcessError) as error:
                            verify(fixture())
                self.assertEqual(error.exception.returncode, 7)
                self.assertEqual(calls, ["as", "objcopy", "as"] +
                                 (["objcopy"] if failing_tool == "objcopy" else []))
                self.assertEqual(len(output.getvalue().splitlines()), 1)
                self.assertTrue(all(not path.parent.exists() for path in paths))
