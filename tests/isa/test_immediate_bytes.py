# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import copy
import io
import shutil
import unittest
from pathlib import Path
import subprocess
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

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_invalid_immediate_widths(self):
        for slot, invalid in ((0, 17), (0, 23), (1, 9), (1, 15),
                              (0, 16.0), (0, True), (0, 0), (0, -8)):
            with self.subTest(slot=slot, invalid=invalid):
                forms = fixture()
                forms[0]["patterns"][0]["explicit_immediate_reads"][slot]["bits_by_operand_size"]["16"] = invalid
                with contextlib.redirect_stdout(io.StringIO()) as output:
                    with self.assertRaisesRegex(ValueError, "invalid encoded immediate width"):
                        verify(forms)
                self.assertEqual(output.getvalue(), "")
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(fixture())
        self.assertEqual(len(output.getvalue().splitlines()), 28)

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
    def test_success_without_new_output_is_rejected(self):
        real_run = subprocess.run
        for failing_tool in ("as", "objcopy"):
            for case in (1, 2):
                with self.subTest(tool=failing_tool, case=case):
                    calls, paths = [], []

                    def run(command, **kwargs):
                        tool = command[0]
                        calls.append(tool)
                        path = Path(command[3] if tool == "as" else command[-1])
                        paths.append(path)
                        if tool == failing_tool and calls.count(tool) == case:
                            return subprocess.CompletedProcess(command, 0)
                        return real_run(command, **kwargs)

                    with patch("check_immediate_bytes.subprocess.run", side_effect=run):
                        with contextlib.redirect_stdout(io.StringIO()) as output:
                            with self.assertRaisesRegex(ValueError, f"{failing_tool} produced no output"):
                                verify(fixture())
                    self.assertEqual(calls, ["as", "objcopy"] * (case - 1) +
                                     (["as"] if failing_tool == "as" else ["as", "objcopy"]))
                    self.assertEqual(len(output.getvalue().splitlines()), case - 1)
                    self.assertTrue(all(not path.parent.exists() for path in paths))

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_sse4a_alternatives_are_exact_and_typed(self):
        for index in (2, 3):
            for slot, opcode in enumerate(("0X78", "0X79")):
                for invalid in (opcode, {opcode: True}, [opcode, 1], [opcode, opcode]):
                    with self.subTest(index=index, slot=slot, invalid=invalid):
                        forms = fixture()
                        forms[index]["patterns"][slot]["literal_bytes"] = invalid
                        with contextlib.redirect_stdout(io.StringIO()) as output:
                            with self.assertRaisesRegex(ValueError, "invalid SSE4a alternatives"):
                                verify(forms)
                        self.assertEqual(output.getvalue(), "")
            forms = fixture()
            forms[index]["patterns"].append({"literal_bytes": ["0X7A"], "explicit_immediate_reads": []})
            with contextlib.redirect_stdout(io.StringIO()) as output:
                with self.assertRaisesRegex(ValueError, "invalid SSE4a alternatives"):
                    verify(forms)
            self.assertEqual(output.getvalue(), "")
        forms = fixture()
        for index in (2, 3):
            forms[index]["patterns"].reverse()
            for pattern in forms[index]["patterns"]:
                pattern["literal_bytes"].insert(0, "0X0F")
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(forms)
        self.assertEqual(len(output.getvalue().splitlines()), 28)

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_raw_comparison_reads_only_expected_length_plus_one(self):
        real_run = subprocess.run
        real_open = Path.open
        for suffix_size in (1, 16 * 1024 * 1024):
            with self.subTest(suffix_size=suffix_size):
                paths, reads = [], []

                def run(command, **kwargs):
                    result = real_run(command, **kwargs)
                    if command[0] == "objcopy":
                        raw = Path(command[-1])
                        paths.append(raw)
                        with real_open(raw, "ab") as stream:
                            stream.truncate(stream.tell() + suffix_size)
                    return result

                def opened(path, *args, **kwargs):
                    stream = real_open(path, *args, **kwargs)
                    if path.name == "fixture.bin" and path in paths:
                        read = stream.read
                        def observed(size=-1):
                            reads.append(size)
                            self.assertEqual(size, 5)  # ENTER is four bytes.
                            return read(size)
                        stream.read = observed
                    return stream

                with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                     patch.object(Path, "open", opened), contextlib.redirect_stdout(io.StringIO()) as output:
                    with self.assertRaisesRegex(ValueError, r"assembler produced c834121700 \(extra bytes\)"):
                        verify(fixture())
                self.assertEqual(reads, [5])
                self.assertEqual(output.getvalue(), "")
                self.assertTrue(paths)
                self.assertTrue(all(not path.parent.exists() for path in paths))

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_single_pattern_forms_reject_extra_or_malformed_alternatives(self):
        for index in (0, 1, 4, 5):
            for variant in ("extra", "empty", "tuple", "dict", "nonmapping"):
                with self.subTest(index=index, variant=variant):
                    forms = fixture()
                    pattern = forms[index]["patterns"][0]
                    pattern["literal_bytes"] = ["0X"]
                    alternatives = {
                        "extra": [pattern, {"literal_bytes": ["0XFF"]}],
                        "empty": [], "tuple": (pattern,),
                        "dict": {"pattern": pattern}, "nonmapping": [None],
                    }
                    forms[index]["patterns"] = alternatives[variant]
                    with patch("check_immediate_bytes.subprocess.run") as run, \
                         contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaisesRegex(ValueError, "invalid single-pattern form"):
                            verify(forms)
                    run.assert_not_called()
                    self.assertEqual(output.getvalue(), "")
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(fixture())
        self.assertEqual(len(output.getvalue().splitlines()), 28)

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_short_or_corrupt_output_stops_at_exact_case(self):
        real_run = subprocess.run
        for case, expected in ((1, bytes.fromhex("c8341217")),
                               (28, bytes.fromhex("48b8f0debc9a78563412"))):
            for actual in (b"", expected[:-1], expected[:-1] + bytes([expected[-1] ^ 1])):
                with self.subTest(case=case, actual=actual.hex()):
                    paths, calls = [], []

                    def run(command, **kwargs):
                        result = real_run(command, **kwargs)
                        calls.append(command[0])
                        if command[0] == "objcopy":
                            raw = Path(command[-1])
                            paths.append(raw)
                            if len(paths) == case:
                                self.assertEqual(raw.read_bytes(), expected)
                                raw.write_bytes(actual)
                        return result

                    with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                         contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaises(ValueError) as caught:
                            verify(fixture())
                    self.assertTrue(str(caught.exception).endswith(
                        f"catalog expects {expected.hex()}, assembler produced {actual.hex()}"))
                    self.assertEqual(calls, ["as", "objcopy"] * case)
                    self.assertEqual(len(output.getvalue().splitlines()), case - 1)
                    self.assertTrue(all(not path.parent.exists() for path in paths))
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(fixture())
        self.assertEqual(len(output.getvalue().splitlines()), 28)
