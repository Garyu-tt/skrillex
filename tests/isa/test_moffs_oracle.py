# SPDX-License-Identifier: GPL-3.0-or-later
"""Regress malformed moffs metadata before invoking an assembler."""
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify


def forms():
    rows = []
    for opcode, width, store in ((0xa0, "b", False), (0xa1, "v", False),
                                 (0xa2, "b", True), (0xa3, "v", True)):
        reg_access, mem_access = ("r", "w") if store else ("w", "r")
        reg = {"slot": "REG0", "expression": "XED_REG_AL" if width == "b" else "OrAX()",
               "access": reg_access, "qualifiers": [reg_access, "IMPL"]}
        mem = {"slot": "MEM0", "expression": "MEM0", "access": mem_access, "qualifiers": [mem_access, width]}
        rows.append({"id": f"fixture-{opcode:02x}", "iclass": "MOV",
                     "operands": [{"items": [mem, reg] if store else [reg, mem]}],
                     "patterns": [{"literal_bytes": [f"0x{opcode:02x}"], "explicit_immediate_reads": [],
                                   "tokens": [f"0x{opcode:02x}", "MEMDISPv()"],
                                   "moffs_bits_by_address_size": {"16": 16, "32": 32, "64": 64}}]})
    return rows


class MoffsOracleTests(unittest.TestCase):
    def test_bad_width_maps_fail_before_assembler(self):
        for bad in ({"16": 16, "32": 32},
                    {"16": 16, "32": 32, "64": 64, "128": 128},
                    {"16": 16, "32": 32, "64": 64.0},
                    {"16": 16, "32": 32, "64": "64"},
                    {"16": 16, "32": 32, "64": True},
                    {"16": 16, "32": 32, "64": 32}, [16, 32, 64]):
            with self.subTest(bad=bad):
                catalog = forms()
                catalog[-1]["patterns"][0]["moffs_bits_by_address_size"] = bad
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaisesRegex(ValueError, "invalid moffs address widths"):
                        verify(catalog)
                    run.assert_not_called()

    def test_missing_and_duplicate_opcode_fail_before_assembler(self):
        for catalog in (forms()[:-1], forms() + forms()[:1]):
            with patch("check_moffs_bytes.subprocess.run") as run:
                with self.assertRaises(ValueError):
                    verify(catalog)
                run.assert_not_called()

    def test_invalid_or_duplicate_identity_fails_before_assembler(self):
        for bad in ("fixture-a0", "", " ", 123, None):
            with self.subTest(bad=bad):
                catalog = forms()
                catalog[-1]["id"] = bad
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaisesRegex(ValueError, "invalid or duplicate form identity"):
                        verify(catalog)
                    run.assert_not_called()

    def test_malformed_pattern_fields_fail_before_assembler(self):
        for field, values in (("explicit_immediate_reads", (None, False, 0, "", {}, ["IMM0"])),
                              ("literal_bytes", ({"0xa3": True}, "0xa3", [], [163], ["0xa3", "0xa3"]))):
            for bad in values:
                with self.subTest(field=field, bad=bad):
                    catalog = forms()
                    catalog[-1]["patterns"][0][field] = bad
                    with patch("check_moffs_bytes.subprocess.run") as run:
                        with self.assertRaises(ValueError):
                            verify(catalog)
                        run.assert_not_called()

    def test_token_width_mismatch_fails_before_assembler(self):
        for tokens in ([], ["MODRM()"], ["OTHER_MEMDISPv()"]):
            with self.subTest(tokens=tokens):
                catalog = forms()
                catalog[0]["patterns"][0]["tokens"] = tokens
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaisesRegex(ValueError, "moffs token/width mismatch"):
                        verify(catalog)
                    run.assert_not_called()
        catalog = forms()
        catalog[0]["patterns"].append({
            "tokens": ["MEMDISPv()"], "moffs_bits_by_address_size": None,
        })
        with patch("check_moffs_bytes.subprocess.run") as run:
            with self.assertRaisesRegex(ValueError, "moffs token/width mismatch"):
                verify(catalog)
            run.assert_not_called()

    def test_unrelated_token_without_width_is_ignored(self):
        catalog = forms()
        catalog[0]["patterns"].append({
            "tokens": ["OTHER_MEMDISPv()"], "moffs_bits_by_address_size": None,
        })
        verify(catalog)


    def test_each_opcode_rejects_the_other_three_operand_layouts(self):
        for dest in range(4):
            for src in range(4):
                if src == dest:
                    continue
                with self.subTest(dest=dest, src=src):
                    catalog = forms()
                    catalog[dest]["operands"] = catalog[src]["operands"]
                    with patch("check_moffs_bytes.subprocess.run") as run:
                        with self.assertRaisesRegex(ValueError, "incorrect moffs data operands"):
                            verify(catalog)
                        run.assert_not_called()

    def test_invalid_token_fields_fail_before_assembler(self):
        for tokens in ("MEMDISPv()", {"MEMDISPv()": True}, None, 1,
                       ["MEMDISPv()", 1], ["MEMDISPv()", "MEMDISPv()"]):
            with self.subTest(tokens=tokens):
                catalog = forms()
                catalog[0]["patterns"][0]["tokens"] = tokens
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaisesRegex(ValueError, "invalid pattern tokens"):
                        verify(catalog)
                    run.assert_not_called()

    def test_opcode_token_mismatch_fails_before_assembler(self):
        for opcode in range(0xa0, 0xa4):
            token = f"0x{opcode:02X}"
            invalid = [["MEMDISPv()"], [token, token, "MEMDISPv()"],
                       [token, "0x90", "MEMDISPv()"]]
            invalid += [[f"0x{other:02X}", "MEMDISPv()"]
                        for other in range(0xa0, 0xa4) if other != opcode]
            for tokens in invalid:
                with self.subTest(opcode=opcode, tokens=tokens):
                    catalog = forms()
                    catalog[opcode - 0xa0]["patterns"][0]["tokens"] = tokens
                    with patch("check_moffs_bytes.subprocess.run", side_effect=AssertionError("assembler must not run")) as run:
                        with self.assertRaisesRegex(ValueError, "moffs opcode token mismatch"):
                            verify(catalog)
                        run.assert_not_called()

    def test_opcode_token_case_normalization(self):
        catalog = forms()
        for form in catalog:
            pattern = form["patterns"][0]
            pattern["tokens"][0] = "0x" + pattern["tokens"][0][2:].upper()
            pattern["literal_bytes"][0] = pattern["literal_bytes"][0].upper()
        verify(catalog)

    def test_corrupt_assembler_bytes_fail_comparison(self):
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        for corrupt in (lambda data: bytes([data[0] ^ 1]) + data[1:],
                        lambda data: data[:-1], lambda data: data + b"\x00"):
            with self.subTest(corrupt=corrupt):
                commands = []

                def run(args, **kwargs):
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    if args[0] == "objcopy":
                        raw = Path(args[-1])
                        raw.write_bytes(corrupt(raw.read_bytes()))
                    return result

                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, r"(?s)fixture-a0: .*expected a037a1"):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy"])
        verify(forms())

    def test_tool_failure_stops_comparisons_and_cleans_temporary_files(self):
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        for fail_at in (1, 2, 3, 4):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()
                failure = subprocess.CalledProcessError(7, "injected tool failure")

                def run(args, **kwargs):
                    commands.append(args[0])
                    obj = Path(args[-2])
                    directories.add(obj.parent)
                    self.assertTrue(obj.parent.is_dir())
                    self.assertIs(kwargs.get("check"), True)
                    if len(commands) == fail_at:
                        # Leave any earlier outputs (or partial current output) in place.
                        Path(args[-1] if args[0] == "objcopy" else obj).write_bytes(b"partial output")
                        raise failure
                    return real_run(args, **kwargs)

                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaises(subprocess.CalledProcessError) as caught:
                        verify(forms())
                self.assertIs(caught.exception, failure)
                self.assertEqual(commands, ["as", "objcopy", "as", "objcopy"][:fail_at])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_opcode_precedes_offset(self):
        for index in range(4):
            with self.subTest(index=index):
                catalog = forms()
                catalog[index]["patterns"][0]["tokens"].reverse()
                with patch("check_moffs_bytes.subprocess.run", side_effect=AssertionError("assembler must not run")) as run:
                    with self.assertRaisesRegex(ValueError, "moffs opcode must precede offset"):
                        verify(catalog)
                    run.assert_not_called()
        verify(forms())

    def test_duplicate_opcode_with_distinct_identity_or_pattern(self):
        from copy import deepcopy
        for index in range(4):
            for duplicate_form in (False, True):
                with self.subTest(index=index, duplicate_form=duplicate_form):
                    catalog = forms()
                    if duplicate_form:
                        duplicate = deepcopy(catalog[index])
                        duplicate["id"] += "-alias"
                        catalog.append(duplicate)
                    else:
                        catalog[index]["patterns"].append(deepcopy(catalog[index]["patterns"][0]))
                    with patch("check_moffs_bytes.subprocess.run", side_effect=AssertionError("assembler must not run")) as run:
                        with self.assertRaisesRegex(ValueError, "unexpected moffs pattern"):
                            verify(catalog)
                        run.assert_not_called()
        verify(forms())

    def test_mismatch_diagnostic_contains_observed_bytes(self):
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        for actual in (b"\xa1\x37\xa1", b"\xa0\x37", b"\xa0\x37\xa1\x00", b""):
            with self.subTest(actual=actual):
                commands = []

                def run(args, **kwargs):
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    if args[0] == "objcopy":
                        Path(args[-1]).write_bytes(actual)
                    return result

                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaises(ValueError) as caught:
                        verify(forms())
                self.assertTrue(str(caught.exception).startswith("fixture-a0: "))
                self.assertTrue(str(caught.exception).endswith(
                    f"expected a037a1, actual {actual.hex() or '<empty>'}"))
                self.assertEqual(commands, ["as", "objcopy"])
        verify(forms())

    def test_tool_timeout_stops_comparisons_and_cleans_temporary_files(self):
        import subprocess
        import sys
        from pathlib import Path
        real_run = subprocess.run
        for fail_at in (1, 2, 3, 4):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()

                def run(args, **kwargs):
                    commands.append(args[0])
                    obj = Path(args[-2])
                    directories.add(obj.parent)
                    self.assertEqual(kwargs.get("timeout"), 10)
                    self.assertIs(kwargs.get("check"), True)
                    if len(commands) == fail_at:
                        Path(args[-1] if args[0] == "objcopy" else obj).write_bytes(b"partial")
                        # Shorten only the injected child's timeout to keep the test fast.
                        return real_run([sys.executable, "-c", "import time; time.sleep(60)"],
                                        check=True, timeout=0.1)
                    return real_run(args, **kwargs)

                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaises(subprocess.TimeoutExpired):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy", "as", "objcopy"][:fail_at])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_success_without_fresh_output_fails_and_cleans_up(self):
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        for fail_at in (1, 2, 3, 4):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()

                def run(args, **kwargs):
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        return subprocess.CompletedProcess(args, 0)
                    return real_run(args, **kwargs)

                tool = "as" if fail_at % 2 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy", "as", "objcopy"][:fail_at])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_oversized_output_is_bounded_and_cleans_up(self):
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        for fail_at in (2, 80):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()

                def run(args, **kwargs):
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        with output.open("r+b") as stream:
                            stream.truncate(1024 * 1024)
                    return result

                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaises(ValueError) as caught:
                        verify(forms())
                message = str(caught.exception)
                self.assertIn("actual prefix", message)
                self.assertIn("(at least ", message)
                self.assertLess(len(message), 300)
                self.assertEqual(commands, ["as", "objcopy"] * (fail_at // 2))
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_reject_symlink_tool_output(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name == "nt":
            self.skipTest("POSIX file symlink fixture")
        real_run = subprocess.run
        for fail_at in (1, 2, 79, 80):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()

                def run(args, **kwargs):
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        target = output.with_name("aliased-output")
                        output.rename(target)
                        output.symlink_to(target.name)
                    return result

                tool = "as" if fail_at % 2 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                        verify(forms())
                self.assertEqual(len(commands), fail_at)
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_reject_hardlinked_tool_output(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name == "nt":
            self.skipTest("POSIX hardlink fixture")
        real_run = subprocess.run
        for fail_at in (1, 2, 79, 80):
            with self.subTest(fail_at=fail_at):
                commands, directories = [], set()

                def run(args, **kwargs):
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        os.link(output, output.with_name("aliased-output"))
                        self.assertEqual(output.stat().st_nlink, 2)
                    return result

                tool = "as" if fail_at % 2 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                        verify(forms())
                self.assertEqual(len(commands), fail_at)
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_malformed_operand_structure_fails_before_assembler(self):
        from copy import deepcopy
        for opcode in range(4):
            malformed = [None, {}, "bad", 1, [], [None], [{}], [{"items": None}],
                         [{"items": {}}], [{"items": "bad"}], [{"items": [None]}],
                         [{"items": [{}]}], [{"items": [{"slot": 1}]}],
                         [{"items": [{"slot": ""}]}]]
            for field in ("expression", "access", "qualifiers"):
                layout = deepcopy(forms()[opcode]["operands"])
                del layout[0]["items"][0][field]
                malformed.append(layout)
            for bad in malformed:
                with self.subTest(opcode=opcode, operands=bad):
                    catalog = forms()
                    catalog[opcode]["operands"] = bad
                    with patch("check_moffs_bytes.subprocess.run") as run:
                        with self.assertRaises(ValueError):
                            verify(catalog)
                        run.assert_not_called()

    def test_unsigned_address_boundaries_with_hardened_oracle(self):
        import io
        from contextlib import redirect_stdout
        output = io.StringIO()
        with redirect_stdout(output):
            verify(forms(), address_boundaries=True)
        self.assertEqual(output.getvalue(),
                         "160 assembler comparisons across 4 MOV moffs forms\n")

    def test_each_data_operand_field_is_checked(self):
        for form_index in range(4):
            for item_index in range(2):
                for field, bad in (("slot", "REG9"), ("expression", "OTHER()"),
                                   ("access", "rw"), ("qualifiers", [])):
                    with self.subTest(form=form_index, item=item_index, field=field):
                        catalog = forms()
                        item = catalog[form_index]["operands"][0]["items"][item_index]
                        item[field] = bad
                        with patch("check_moffs_bytes.subprocess.run") as run:
                            with self.assertRaisesRegex(ValueError, "incorrect moffs data operands"):
                                verify(catalog)
                            run.assert_not_called()
        verify(forms())

    def test_raw_read_budget_is_enforced_on_every_comparison(self):
        from contextlib import contextmanager
        from pathlib import Path
        import subprocess
        from unittest.mock import Mock
        real_open, real_run = Path.open, subprocess.run
        for boundaries, total in ((False, 40), (True, 160)):
            for corrupt_at in (None, 1, total):
                with self.subTest(boundaries=boundaries, corrupt_at=corrupt_at):
                    sizes, reads, directories = [], [], set()

                    def run(args, **kwargs):
                        result = real_run(args, **kwargs)
                        if args[0] == "objcopy":
                            output = Path(args[-1])
                            directories.add(output.parent)
                            sizes.append(output.stat().st_size)
                            if len(sizes) == corrupt_at:
                                with real_open(output, "r+b") as stream:
                                    stream.truncate(1024 * 1024)
                        return result

                    @contextmanager
                    def checked_reader(path, *args, **kwargs):
                        with real_open(path, *args, **kwargs) as stream:
                            reader = Mock(wraps=stream)
                            try:
                                yield reader
                            finally:
                                reader.read.assert_called_once_with(sizes[-1] + 2)
                                reads.append(sizes[-1])

                    def open_path(path, *args, **kwargs):
                        mode = args[0] if args else kwargs.get("mode", "r")
                        if path.name == "case.bin" and mode == "rb":
                            return checked_reader(path, *args, **kwargs)
                        return real_open(path, *args, **kwargs)

                    with patch.object(Path, "open", new=open_path), \
                         patch("check_moffs_bytes.subprocess.run", side_effect=run):
                        if corrupt_at is None:
                            verify(forms(), address_boundaries=boundaries)
                        else:
                            with self.assertRaisesRegex(ValueError, "actual prefix"):
                                verify(forms(), address_boundaries=boundaries)
                    self.assertEqual(len(sizes), corrupt_at or total)
                    self.assertEqual(reads, sizes)
                    self.assertEqual(len(directories), 1)
                    self.assertFalse(next(iter(directories)).exists())
