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
    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_late_byte_mismatch_withholds_all_evidence(self):
        real_run = subprocess.run
        for case in (2, 14, 28):
            with self.subTest(case=case):
                calls = []

                def run(command, **kwargs):
                    result = real_run(command, **kwargs)
                    if command[0] == "objcopy":
                        calls.append(Path(command[-1]))
                        if len(calls) == case:
                            raw = calls[-1]
                            data = raw.read_bytes()
                            raw.write_bytes(bytes([data[0] ^ 1]) + data[1:])
                    return result

                with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                        contextlib.redirect_stdout(io.StringIO()) as output:
                    with self.assertRaisesRegex(ValueError, "assembler produced"):
                        verify(fixture())
                self.assertEqual(len(calls), case)
                self.assertEqual(output.getvalue(), "")
                self.assertTrue(all(not path.parent.exists() for path in calls))

    def test_late_malformed_metadata_refused_before_any_assembly(self):
        for index in (2, 3, 4, 5):
            for invalid in ("missing-slot", "bool-slot", "missing-width", "bad-width",
                            "missing-width-map", "extra-width-key"):
                with self.subTest(index=index, invalid=invalid):
                    forms = fixture()
                    read = forms[index]["patterns"][0]["explicit_immediate_reads"][0]
                    if invalid == "missing-slot":
                        del read["slot"]
                    elif invalid == "bool-slot":
                        read["slot"] = False
                    elif invalid == "missing-width":
                        del read["bits_by_operand_size"]["64"]
                    elif invalid == "bad-width":
                        read["bits_by_operand_size"]["64"] = True
                    elif invalid == "missing-width-map":
                        del read["bits_by_operand_size"]
                    else:
                        read["bits_by_operand_size"]["128"] = 8
                    with patch("check_immediate_bytes.subprocess.run") as run, \
                            contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaises(ValueError):
                            verify(forms)
                    run.assert_not_called()
                    self.assertEqual(output.getvalue(), "")

    def test_duplicate_ids_are_rejected_before_assembly(self):
        forms = fixture()
        with self.assertRaisesRegex(ValueError, "duplicate catalog form ID"):
            verify(forms + [copy.deepcopy(forms[0])])

    def test_non_sse4a_patterns_are_exact_before_assembly(self):
        for index in (0, 1, 4, 5):
            valid = fixture()[index]["patterns"][0]
            for invalid in ([], [valid, copy.deepcopy(valid)], {"pattern": valid}, [None]):
                with self.subTest(index=index, invalid=invalid):
                    forms = fixture()
                    forms[index]["patterns"] = invalid
                    with patch("check_immediate_bytes.subprocess.run") as run:
                        with self.assertRaisesRegex(ValueError, "expected exactly one immediate alternative"):
                            verify(forms)
                    run.assert_not_called()

    def test_non_sse4a_spoofed_opcode_cannot_hide_extra_pattern(self):
        forms = fixture()
        forms[0]["patterns"][0]["literal_bytes"] = ["0X"]
        forms[0]["patterns"].append({"literal_bytes": ["0XFF"], "explicit_immediate_reads": []})
        with patch("check_immediate_bytes.subprocess.run") as run:
            with self.assertRaisesRegex(ValueError, "expected exactly one immediate alternative"):
                verify(forms)
            run.assert_not_called()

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
                    self.assertEqual(output.getvalue(), "")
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
    def test_all_width_keys_are_valid_even_for_unexercised_operand_sizes(self):
        for index in (2, 3):
            for slot in (0, 1):
                for invalid in ({"32": 8, "64": 8},
                                {"16": 8, "32": 8, "64": 8, "128": 8},
                                {"16": True, "32": 8, "64": 8},
                                {"16": 9, "32": 8, "64": 8},
                                {"16": 8.0, "32": 8, "64": 8},
                                {"16": None, "32": 8, "64": 8}):
                    with self.subTest(index=index, slot=slot, invalid=invalid):
                        forms = fixture()
                        forms[index]["patterns"][0]["explicit_immediate_reads"][slot]["bits_by_operand_size"] = invalid
                        with contextlib.redirect_stdout(io.StringIO()):
                            with self.assertRaisesRegex(ValueError, "invalid encoded immediate width"):
                                verify(forms)

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_symlink_output_is_rejected(self):
        real_run = subprocess.run
        for failing_tool in ("as", "objcopy"):
            for case in (1, 2):
                with self.subTest(tool=failing_tool, case=case):
                    calls, paths = [], []

                    def run(command, **kwargs):
                        result = real_run(command, **kwargs)
                        tool = command[0]
                        calls.append(tool)
                        path = Path(command[3] if tool == "as" else command[-1])
                        paths.append(path)
                        if tool == failing_tool and calls.count(tool) == case:
                            target = path.with_name(path.name + ".actual")
                            path.rename(target)
                            path.symlink_to(target.name)
                        return result

                    with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                         contextlib.redirect_stdout(io.StringIO()) as output:
                        with self.assertRaisesRegex(ValueError, f"{failing_tool} produced a symbolic link"):
                            verify(fixture())
                    self.assertEqual(calls, ["as", "objcopy"] * (case - 1) +
                                     (["as"] if failing_tool == "as" else ["as", "objcopy"]))
                    self.assertEqual(output.getvalue(), "")
                    self.assertTrue(all(not path.parent.exists() for path in paths))

    def test_immediate_reads_must_be_a_list_of_records_before_assembly(self):
        for index, form in enumerate(fixture()):
            for alternative in range(len(form["patterns"])):
                for invalid in ({}, "", None, False, 0, [None], ["slot"]):
                    with self.subTest(index=index, alternative=alternative, invalid=invalid):
                        forms = fixture()
                        forms[index]["patterns"][alternative]["explicit_immediate_reads"] = invalid
                        with patch("check_immediate_bytes.subprocess.run") as run:
                            with self.assertRaisesRegex(ValueError, "invalid immediate read records"):
                                verify(forms)
                        run.assert_not_called()

    def test_missing_immediate_reads_is_rejected_before_assembly(self):
        for index, form in enumerate(fixture()):
            for alternative in range(len(form["patterns"])):
                with self.subTest(index=index, alternative=alternative):
                    forms = fixture()
                    del forms[index]["patterns"][alternative]["explicit_immediate_reads"]
                    with patch("check_immediate_bytes.subprocess.run") as run:
                        with self.assertRaisesRegex(ValueError, "invalid immediate read records"):
                            verify(forms)
                    run.assert_not_called()

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_late_tool_errors_withhold_all_evidence(self):
        real_run = subprocess.run
        for tool in ("as", "objcopy"):
            for case in (2, 28):
                for error in (subprocess.CalledProcessError, subprocess.TimeoutExpired):
                    with self.subTest(tool=tool, case=case, error=error.__name__):
                        calls, paths = [], []

                        def run(command, **kwargs):
                            current = command[0]
                            calls.append(current)
                            path = Path(command[3] if current == "as" else command[-1])
                            paths.append(path)
                            if current == tool and calls.count(tool) == case:
                                path.write_bytes(b"partial")
                                if error is subprocess.CalledProcessError:
                                    raise error(7, command)
                                raise error(command, kwargs["timeout"])
                            return real_run(command, **kwargs)

                        with patch("check_immediate_bytes.subprocess.run", side_effect=run), \
                                contextlib.redirect_stdout(io.StringIO()) as output:
                            with self.assertRaises(error):
                                verify(fixture())
                        self.assertEqual(calls, ["as", "objcopy"] * (case - 1) +
                                         (["as"] if tool == "as" else ["as", "objcopy"]))
                        self.assertEqual(output.getvalue(), "")
                        self.assertTrue(all(not path.parent.exists() for path in paths))

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_cleanup_failure_withholds_all_evidence(self):
        import tempfile
        real_directory = tempfile.TemporaryDirectory
        real_run = subprocess.run
        for fail_cleanup in (False, True):
            with self.subTest(fail_cleanup=fail_cleanup):
                calls, paths = [], []
                with contextlib.redirect_stdout(io.StringIO()) as output:
                    class ObservedDirectory(real_directory):
                        def __exit__(self, *args):
                            self_test.assertEqual(output.getvalue(), "")
                            result = super().__exit__(*args)
                            if fail_cleanup:
                                raise OSError("injected cleanup failure")
                            return result

                    self_test = self

                    def run(command, **kwargs):
                        calls.append(command[0])
                        paths.append(Path(command[3] if command[0] == "as" else command[-1]))
                        return real_run(command, **kwargs)

                    with patch("check_immediate_bytes.tempfile.TemporaryDirectory", ObservedDirectory), \
                            patch("check_immediate_bytes.subprocess.run", side_effect=run):
                        if fail_cleanup:
                            with self.assertRaisesRegex(OSError, "injected cleanup failure"):
                                verify(fixture())
                        else:
                            verify(fixture())
                self.assertEqual(calls, ["as", "objcopy"] * 28)
                self.assertTrue(all(not path.parent.exists() for path in paths))
                self.assertEqual(len(output.getvalue().splitlines()), 0 if fail_cleanup else 28)
