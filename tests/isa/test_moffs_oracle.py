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


    def test_output_bound_transition_is_exact(self):
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        # First and last comparisons use different instruction lengths.
        for fail_at in (2, 80):
            for extra in (1, 2, 3):
                with self.subTest(fail_at=fail_at, extra=extra):
                    commands, directories = [], set()
                    expected = b""
                    def run(args, **kwargs):
                        nonlocal expected
                        result = real_run(args, **kwargs)
                        commands.append(args[0])
                        output = Path(args[-2] if args[0] == "as" else args[-1])
                        directories.add(output.parent)
                        if len(commands) == fail_at:
                            expected = output.read_bytes()
                            output.write_bytes(expected + b"\xa5" * extra)
                        return result
                    with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                        with self.assertRaises(ValueError) as caught:
                            verify(forms())
                    self.assertTrue(expected)
                    message = str(caught.exception)
                    self.assertIn("expected " + expected.hex(), message)
                    if extra == 1:
                        self.assertTrue(message.endswith("actual " + (expected + b"\xa5").hex()))
                    else:
                        prefix = expected + b"\xa5\xa5"
                        self.assertTrue(message.endswith(
                            f"actual prefix {prefix.hex()} (at least {len(prefix)} bytes)"))
                    self.assertEqual(commands, ["as", "objcopy"] * (fail_at // 2))
                    self.assertEqual(len(directories), 1)
                    self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_symlink_output_is_not_fresh_regular_artifact(self):
        import subprocess
        import tempfile
        from pathlib import Path
        for fail_at in (1, 2):
            with self.subTest(fail_at=fail_at), tempfile.TemporaryDirectory() as outside:
                target = Path(outside) / "existing"
                # The first raw comparison is A0 with a 16-bit address.
                original = bytes.fromhex("a037a1")
                target.write_bytes(original)
                probe = Path(outside) / "probe"
                try:
                    probe.symlink_to(target)
                except (OSError, NotImplementedError):
                    self.skipTest("symlink creation is unavailable")
                probe.unlink()
                commands, directories = [], set()

                def run(args, **kwargs):
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        output.symlink_to(target)
                    elif len(commands) == 1:
                        output.write_bytes(b"object")
                    else:
                        raise AssertionError("must stop before further tool calls")
                    return subprocess.CompletedProcess(args, 0)

                tool = "as" if fail_at == 1 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy"][:fail_at])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
                self.assertEqual(target.read_bytes(), original)


    def test_hardlink_output_is_not_fresh_regular_artifact(self):
        import os
        import subprocess
        import tempfile
        from pathlib import Path
        real_run = subprocess.run
        for fail_at in (1, 2):
            with self.subTest(fail_at=fail_at), tempfile.TemporaryDirectory() as outside:
                target = Path(outside) / "existing"
                commands, directories = [], set()
                original = None

                def run(args, **kwargs):
                    nonlocal original
                    result = real_run(args, **kwargs)
                    commands.append(args[0])
                    output = Path(args[-2] if args[0] == "as" else args[-1])
                    directories.add(output.parent)
                    if len(commands) == fail_at:
                        original = output.read_bytes()
                        output.rename(target)
                        os.link(target, output)
                    return result

                tool = "as" if fail_at == 1 else "objcopy"
                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy"][:fail_at])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
                self.assertTrue(original)
                self.assertEqual(target.read_bytes(), original)
                self.assertEqual(target.stat().st_nlink, 1)
        verify(forms())



    def test_nonregular_tool_output_is_refused_without_further_calls(self):
        import os
        import subprocess
        from pathlib import Path
        real_run = subprocess.run
        kinds = ["directory"]
        if hasattr(os, "mkfifo"):
            kinds.append("fifo")
        for kind in kinds:
            for fail_at in (1, 2):
                with self.subTest(kind=kind, fail_at=fail_at):
                    commands, directories = [], set()

                    def run(args, **kwargs):
                        result = real_run(args, **kwargs)
                        commands.append(args[0])
                        output = Path(args[-2] if args[0] == "as" else args[-1])
                        directories.add(output.parent)
                        if len(commands) == fail_at:
                            output.unlink()
                            if kind == "directory":
                                output.mkdir()
                            else:
                                os.mkfifo(output)
                        return result

                    tool = "as" if fail_at == 1 else "objcopy"
                    with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                        with self.assertRaisesRegex(ValueError, f"{tool} produced no fresh output"):
                            verify(forms())
                    self.assertEqual(commands, ["as", "objcopy"][:fail_at])
                    self.assertEqual(len(directories), 1)
                    self.assertFalse(next(iter(directories)).exists())
        verify(forms())


    def test_raw_replacement_after_metadata_check_is_refused(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX replacement semantics required")
        real_lstat = Path.lstat
        real_run = subprocess.run
        for kind in ("regular", "symlink"):
            with self.subTest(kind=kind):
                commands, directories = [], set()
                replaced = False

                def run(args, **kwargs):
                    commands.append(args[0])
                    directories.add(Path(args[-2] if args[0] == "as" else args[-1]).parent)
                    return real_run(args, **kwargs)

                def lstat(path, *args, **kwargs):
                    nonlocal replaced
                    metadata = real_lstat(path, *args, **kwargs)
                    if path.name == "case.bin" and not replaced:
                        replaced = True
                        original = path.with_name("original.bin")
                        path.rename(original)
                        if kind == "regular":
                            path.write_bytes(original.read_bytes())
                        else:
                            path.symlink_to(original)
                    return metadata

                with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                    with patch.object(Path, "lstat", lstat):
                        with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                            verify(forms())
                self.assertTrue(replaced)
                self.assertEqual(commands, ["as", "objcopy"])
                self.assertEqual(len(directories), 1)
                self.assertFalse(next(iter(directories)).exists())
        verify(forms())


    def test_raw_reader_bounded_short_reads_and_metadata_change(self):
        import os
        import tempfile
        from pathlib import Path
        from check_moffs_bytes import read_fresh_raw

        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / "raw"
            original = bytes(range(16))
            raw.write_bytes(original)
            real_read = os.read
            requests = []

            def short_read(fd, size):
                requests.append(size)
                return real_read(fd, min(size, 2))

            with patch("check_moffs_bytes.os.read", side_effect=short_read):
                self.assertEqual(read_fresh_raw(raw, 5, "fixture"), original[:5])
            self.assertEqual(requests, [5, 3, 1])
            with patch("check_moffs_bytes.os.read", return_value=b""):
                with self.assertRaisesRegex(ValueError, "raw output changed"):
                    read_fresh_raw(raw, 5, "fixture")

            def mutate_metadata(fd, size):
                data = real_read(fd, size)
                before = raw.stat()
                os.utime(raw, ns=(before.st_atime_ns, before.st_mtime_ns - 10_000_000_000))
                return data

            with patch("check_moffs_bytes.os.read", side_effect=mutate_metadata):
                with self.assertRaisesRegex(ValueError, "raw output changed"):
                    read_fresh_raw(raw, 5, "fixture")
            self.assertEqual(raw.read_bytes(), original)
            self.assertEqual(read_fresh_raw(raw, 5, "fixture"), original[:5])


    def test_cli_refuses_duplicate_catalog_keys(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        cli = Path(__file__).with_name("check_moffs_bytes.py")
        valid = json.dumps({"forms": forms()})
        cases = (
            valid.replace('"forms":', '"forms": [], "forms":', 1),
            valid.replace('"iclass": "MOV"', '"iclass": "ADD", "iclass": "MOV"', 1),
            valid.replace('"16": 16', '"16": 64, "\\u0031\\u0036": 16', 1),
        )
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            for source in cases:
                with self.subTest(source=source[:100]):
                    self.assertNotEqual(source, valid)
                    catalog.write_text(source, encoding="utf-8")
                    result = subprocess.run([sys.executable, cli, catalog],
                                            capture_output=True, text=True, timeout=15)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertIn("duplicate catalog key", result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(catalog.read_text(encoding="utf-8"), source)
            catalog.write_text(valid, encoding="utf-8")
            result = subprocess.run([sys.executable, cli, catalog],
                                    capture_output=True, text=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("40 assembler comparisons", result.stdout)


    def test_cli_refuses_non_json_constants(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        cli = Path(__file__).with_name("check_moffs_bytes.py")
        valid = json.dumps({"forms": forms(), "diagnostic": "NaN"})
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            for constant in ("NaN", "Infinity", "-Infinity"):
                for nested in (False, True):
                    with self.subTest(constant=constant, nested=nested):
                        source = (valid.replace('"iclass": "MOV"', '"extra": '+constant+', "iclass": "MOV"', 1)
                                  if nested else valid.replace('"diagnostic": "NaN"', '"diagnostic": '+constant))
                        self.assertNotEqual(source, valid)
                        catalog.write_text(source, encoding="utf-8")
                        result = subprocess.run([sys.executable, cli, catalog],
                                                capture_output=True, text=True, timeout=15)
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertIn("non-JSON catalog constant", result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertEqual(catalog.read_text(encoding="utf-8"), source)
            catalog.write_text(valid, encoding="utf-8")
            result = subprocess.run([sys.executable, cli, catalog],
                                    capture_output=True, text=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("40 assembler comparisons", result.stdout)


    def test_cli_requires_strict_utf8_catalog(self):
        import json
        import subprocess
        import sys
        import tempfile
        from pathlib import Path

        cli = Path(__file__).with_name("check_moffs_bytes.py")
        valid = json.dumps({"forms": forms(), "diagnostic": "TEXT"})
        invalid = (
            valid.encode("utf-16"),
            valid.encode("utf-32"),
            valid.encode("utf-16-le"),
            b"\xef\xbb\xbf" + valid.encode("utf-8"),
            valid.encode("utf-8").replace(b"TEXT", b"\xed\xa0\x80"),
        )
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "catalog.json"
            for index, source in enumerate(invalid):
                with self.subTest(index=index):
                    catalog.write_bytes(source)
                    result = subprocess.run([sys.executable, cli, catalog],
                                            capture_output=True, text=True, timeout=15)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(catalog.read_bytes(), source)
            catalog.write_bytes(valid.replace("TEXT", "\u00e9").encode("utf-8"))
            result = subprocess.run([sys.executable, cli, catalog],
                                    capture_output=True, text=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("40 assembler comparisons", result.stdout)


    def test_raw_read_failure_after_partial_read_closes_descriptor_and_cleans(self):
        import errno
        import os
        import subprocess
        from pathlib import Path

        real_read, real_run, real_open, real_close = os.read, subprocess.run, os.open, os.close
        commands, directories, opened, closed, requests = [], set(), [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            directories.add(Path(args[-2] if args[0] == "as" else args[-1]).parent)
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if Path(path).name == "case.bin":
                opened.append(fd)
            return fd

        def read(fd, size):
            if not opened or fd != opened[-1] or closed:
                return real_read(fd, size)
            requests.append(size)
            if len(requests) == 1:
                return real_read(fd, 1)
            raise OSError(errno.EIO, "injected raw read failure")

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened") as caught:
                verify(forms())
        self.assertIsInstance(caught.exception.__cause__, OSError)
        self.assertEqual(caught.exception.__cause__.errno, errno.EIO)
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(requests, [5, 4])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(directories), 1)
        self.assertFalse(next(iter(directories)).exists())
        verify(forms())

    def test_raw_read_and_close_faults_preserve_primary_and_report_cleanup(self):
        import errno
        import os
        import subprocess
        from pathlib import Path

        real_run, real_open, real_close, real_read = subprocess.run, os.open, os.close, os.read
        commands, directories, opened, closed = [], set(), [], []

        def run(args, **kwargs):
            commands.append(args[0])
            directories.add(Path(args[-2] if args[0] == "as" else args[-1]).parent)
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if Path(path).name == "case.bin":
                opened.append(fd)
            return fd

        def read(fd, size):
            if opened and fd == opened[-1] and not closed:
                raise OSError(errno.EIO, "primary raw read fault")
            return real_read(fd, size)

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
                raise OSError(errno.EBADF, "injected cleanup fault after real close")
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened") as caught:
                verify(forms())
        self.assertIsInstance(caught.exception.__cause__, OSError)
        self.assertEqual(caught.exception.__cause__.errno, errno.EIO)
        self.assertIn("cleanup fault", str(caught.exception.__cause__.__notes__))
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(directories), 1)
        self.assertFalse(next(iter(directories)).exists())
        verify(forms())


    def test_raw_close_only_fault_refuses_success_and_cleans(self):
        import errno
        import os
        import subprocess
        from pathlib import Path

        real_run, real_open, real_close = subprocess.run, os.open, os.close
        commands, directories, opened, closed = [], set(), [], []

        def run(args, **kwargs):
            commands.append(args[0])
            directories.add(Path(args[-2] if args[0] == "as" else args[-1]).parent)
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if Path(path).name == "case.bin":
                opened.append(fd)
            return fd

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
                raise OSError(errno.EIO, "injected close-only fault after real close")
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened") as caught:
                verify(forms())
        self.assertIsInstance(caught.exception.__cause__, OSError)
        self.assertEqual(caught.exception.__cause__.errno, errno.EIO)
        self.assertIn("close-only fault", str(caught.exception.__cause__))
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(directories), 1)
        self.assertFalse(next(iter(directories)).exists())
        verify(forms())


    def test_raw_path_disappears_after_read(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX unlink semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, raw_paths, opened, closed = [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                raw_paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if raw_paths and Path(path) == raw_paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and raw_paths[-1].exists():
                raw_paths[-1].unlink()
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(raw_paths), 1)
        self.assertFalse(raw_paths[0].parent.exists())
        verify(forms())


    def test_raw_link_created_during_read(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX hard links required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, links = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if paths and Path(path) == paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not links:
                alias = paths[-1].with_name("alias.bin")
                os.link(paths[-1], alias)
                self.assertEqual(os.fstat(fd).st_nlink, 2)
                links.append(alias)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(links), 1)
        self.assertFalse(links[0].parent.exists())
        verify(forms())


    def test_raw_permissions_changed_during_read(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX permission bits required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, changes = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if paths and Path(path) == paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not changes:
                before = os.fstat(fd)
                os.chmod(paths[-1], (before.st_mode & 0o777) ^ 0o100)
                after = os.fstat(fd)
                self.assertNotEqual(before.st_mode, after.st_mode)
                self.assertEqual(before.st_size, after.st_size)
                self.assertEqual(before.st_mtime_ns, after.st_mtime_ns)
                changes.append(paths[-1])
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(changes), 1)
        self.assertFalse(changes[0].parent.exists())
        verify(forms())

    def test_raw_ownership_metadata_changes_fail_closed(self):
        import os
        import tempfile
        from pathlib import Path
        from types import SimpleNamespace
        from check_moffs_bytes import read_fresh_raw
        if os.name != "posix":
            self.skipTest("POSIX ownership metadata required")
        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / "raw"
            original = b"assembler bytes"
            raw.write_bytes(original)
            real_fstat, real_lstat, real_close = os.fstat, Path.lstat, os.close
            def changed(metadata, field):
                fields = ("st_dev", "st_ino", "st_mode", "st_nlink", "st_size",
                          "st_mtime_ns", "st_ctime_ns", "st_uid", "st_gid")
                values = {key: getattr(metadata, key) for key in fields}
                values[field] += 1
                return SimpleNamespace(**values)
            for field in ("st_uid", "st_gid"):
                for phase in ("opened", "descriptor", "path"):
                    with self.subTest(field=field, phase=phase):
                        calls = {"fd": 0, "path": 0}
                        closed = []
                        def fstat(fd):
                            metadata = real_fstat(fd)
                            calls["fd"] += 1
                            return changed(metadata, field) if (phase, calls["fd"]) in (
                                ("opened", 1), ("descriptor", 2)) else metadata
                        def lstat(path):
                            metadata = real_lstat(path)
                            if path == raw:
                                calls["path"] += 1
                                if phase == "path" and calls["path"] == 2:
                                    return changed(metadata, field)
                            return metadata
                        def close(fd):
                            real_close(fd)
                            closed.append(fd)
                        with patch("check_moffs_bytes.os.fstat", side_effect=fstat), \
                             patch.object(Path, "lstat", lstat), \
                             patch("check_moffs_bytes.os.close", side_effect=close):
                            with self.assertRaisesRegex(ValueError, "raw output changed"):
                                read_fresh_raw(raw, len(original), "fixture")
                        self.assertEqual(len(closed), 1)
                        self.assertEqual(raw.read_bytes(), original)
                        self.assertEqual(read_fresh_raw(raw, len(original), "fixture"), original)

    def test_raw_same_size_content_change_after_read_is_refused(self):
        import os
        import subprocess
        from pathlib import Path

        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, changed = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if paths and Path(path) == paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not changed:
                before = os.fstat(fd)
                path = paths[-1]
                with path.open("r+b") as stream:
                    first = stream.read(1)
                    self.assertTrue(first)
                    stream.seek(0)
                    stream.write(bytes([first[0] ^ 1]))
                # Set an unambiguously different timestamp even on coarse filesystems.
                os.utime(path, ns=(before.st_atime_ns, before.st_mtime_ns - 2_000_000_000))
                after = os.fstat(fd)
                self.assertEqual(before.st_size, after.st_size)
                self.assertNotEqual(before.st_mtime_ns, after.st_mtime_ns)
                changed.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(changed), 1)
        self.assertFalse(changed[0].parent.exists())
        verify(forms())

    def test_raw_real_truncation_after_read_is_refused(self):
        import os
        import subprocess
        from pathlib import Path

        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, changed = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if paths and Path(path) == paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not changed:
                before = os.fstat(fd)
                path = paths[-1]
                os.truncate(path, 0)
                after = os.fstat(fd)
                self.assertGreater(before.st_size, 0)
                self.assertEqual(after.st_size, 0)
                changed.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(changed), 1)
        self.assertFalse(changed[0].parent.exists())
        verify(forms())


    def test_raw_real_growth_after_read_is_refused(self):
        import os
        import subprocess
        from pathlib import Path

        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, changed = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if paths and Path(path) == paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not changed:
                before = os.fstat(fd)
                path = paths[-1]
                with path.open("ab") as stream:
                    stream.write(b"\xa5")
                after = os.fstat(fd)
                self.assertGreater(before.st_size, 0)
                self.assertEqual(after.st_size, before.st_size + 1)
                changed.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(changed), 1)
        self.assertFalse(changed[0].parent.exists())
        verify(forms())


    def test_raw_identical_replacement_after_read(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX rename semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, raw_paths, opened, closed, replaced = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                raw_paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if raw_paths and Path(path) == raw_paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not replaced:
                path = raw_paths[-1]
                original = path.with_name("original.bin")
                before = os.fstat(fd)
                path.rename(original)
                payload = original.read_bytes()
                path.write_bytes(payload)
                self.assertEqual(path.read_bytes(), payload)
                self.assertEqual(path.stat().st_size, before.st_size)
                self.assertNotEqual(path.stat().st_ino, before.st_ino)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                replaced.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(raw_paths), 1)
        self.assertEqual(replaced, raw_paths)
        self.assertFalse(raw_paths[0].parent.exists())
        verify(forms())


    def test_raw_symlink_substitution_after_read(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX rename semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, raw_paths, opened, closed, replaced = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                raw_paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if raw_paths and Path(path) == raw_paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not replaced:
                path = raw_paths[-1]
                original = path.with_name("original.bin")
                before = os.fstat(fd)
                path.rename(original)
                payload = original.read_bytes()
                path.symlink_to(original.name)
                self.assertTrue(path.is_symlink())
                self.assertEqual(path.read_bytes(), payload)
                self.assertEqual(path.stat().st_size, before.st_size)
                self.assertNotEqual(path.lstat().st_ino, before.st_ino)
                self.assertEqual(path.stat().st_ino, before.st_ino)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                replaced.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(raw_paths), 1)
        self.assertEqual(replaced, raw_paths)
        self.assertFalse(raw_paths[0].parent.exists())
        verify(forms())


    def test_raw_fifo_substitution_after_read(self):
        import os
        import subprocess
        import stat
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX FIFO semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, raw_paths, opened, closed, replaced = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                raw_paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if raw_paths and Path(path) == raw_paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not replaced:
                path = raw_paths[-1]
                original = path.with_name("original.bin")
                before = os.fstat(fd)
                path.rename(original)
                os.mkfifo(path)
                self.assertTrue(stat.S_ISFIFO(path.lstat().st_mode))
                self.assertEqual(original.stat().st_size, before.st_size)
                self.assertNotEqual(path.lstat().st_ino, before.st_ino)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                replaced.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(raw_paths), 1)
        self.assertEqual(replaced, raw_paths)
        self.assertFalse(raw_paths[0].parent.exists())
        verify(forms())


    def test_raw_directory_substitution_after_read(self):
        import os
        import subprocess
        import stat
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX directory rename semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, raw_paths, opened, closed, replaced = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                raw_paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            fd = real_open(path, flags, *args, **kwargs)
            if raw_paths and Path(path) == raw_paths[-1]:
                opened.append(fd)
            return fd

        def read(fd, size):
            data = real_read(fd, size)
            if opened and fd == opened[-1] and data and not replaced:
                path = raw_paths[-1]
                original = path.with_name("original.bin")
                before = os.fstat(fd)
                path.rename(original)
                path.mkdir()
                self.assertTrue(stat.S_ISDIR(path.lstat().st_mode))
                self.assertEqual(original.stat().st_size, before.st_size)
                self.assertNotEqual(path.lstat().st_ino, before.st_ino)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                replaced.append(path)
            return data

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(len(raw_paths), 1)
        self.assertEqual(replaced, raw_paths)
        self.assertFalse(raw_paths[0].parent.exists())
        verify(forms())


    def test_raw_directory_substitution_at_open_never_reads(self):
        import os
        import subprocess
        import stat
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX directory open semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, reads = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            if paths and Path(path) == paths[-1]:
                path = Path(path)
                before = path.lstat()
                original = path.with_name("original.bin")
                path.rename(original)
                path.mkdir()
                self.assertEqual(original.stat().st_ino, before.st_ino)
                fd = real_open(path, flags, *args, **kwargs)
                opened.append(fd)
                self.assertTrue(stat.S_ISDIR(os.fstat(fd).st_mode))
                return fd
            return real_open(path, flags, *args, **kwargs)

        def read(fd, size):
            if opened and fd == opened[-1] and not closed:
                reads.append(fd)
            return real_read(fd, size)

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(reads, [])
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].parent.exists())
        verify(forms())


    def test_raw_fifo_substitution_at_open_never_reads(self):
        import os
        import subprocess
        import stat
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX FIFO open semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, reads = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            if paths and Path(path) == paths[-1]:
                path = Path(path)
                before = path.lstat()
                original = path.with_name("original.bin")
                path.rename(original)
                os.mkfifo(path)
                self.assertTrue(flags & os.O_NONBLOCK)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                fd = real_open(path, flags, *args, **kwargs)
                opened.append(fd)
                self.assertTrue(stat.S_ISFIFO(os.fstat(fd).st_mode))
                return fd
            return real_open(path, flags, *args, **kwargs)

        def read(fd, size):
            if opened and fd == opened[-1] and not closed:
                reads.append(fd)
            return real_read(fd, size)

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(reads, [])
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].parent.exists())
        verify(forms())


    def test_raw_symlink_substitution_at_open_never_reads(self):
        import os
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX no-follow open semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, reads = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            if paths and Path(path) == paths[-1]:
                path = Path(path)
                before = path.lstat()
                original = path.with_name("original.bin")
                path.rename(original)
                path.symlink_to(original.name)
                self.assertTrue(flags & os.O_NOFOLLOW)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                self.assertTrue(path.is_symlink())
                self.assertEqual(path.stat().st_ino, before.st_ino)
                opened.append("attempt")
                fd = real_open(path, flags, *args, **kwargs)
                opened.append(fd)
                return fd
            return real_open(path, flags, *args, **kwargs)

        def read(fd, size):
            if opened and fd == opened[-1] and not closed:
                reads.append(fd)
            return real_read(fd, size)

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(opened, ["attempt"])
        self.assertEqual(closed, [])
        self.assertEqual(reads, [])
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].parent.exists())
        verify(forms())

    def test_raw_hardlink_creation_at_open_never_reads(self):
        import os
        import subprocess
        import stat
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX hard link semantics required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, reads = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            if paths and Path(path) == paths[-1]:
                path = Path(path)
                before = path.lstat()
                alias = path.with_name("alias.bin")
                os.link(path, alias)
                self.assertEqual(before.st_nlink, 1)
                self.assertEqual(alias.stat().st_ino, before.st_ino)
                fd = real_open(path, flags, *args, **kwargs)
                opened.append(fd)
                metadata = os.fstat(fd)
                self.assertTrue(stat.S_ISREG(metadata.st_mode))
                self.assertEqual(metadata.st_nlink, 2)
                self.assertEqual(metadata.st_ino, before.st_ino)
                return fd
            return real_open(path, flags, *args, **kwargs)

        def read(fd, size):
            if opened and fd == opened[-1] and not closed:
                reads.append(fd)
            return real_read(fd, size)

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(reads, [])
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].parent.exists())
        verify(forms())

    def test_raw_identical_replacement_at_open_never_reads(self):
        import os
        import subprocess
        import stat
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX inode identity required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        commands, paths, opened, closed, reads = [], [], [], [], []

        def run(args, **kwargs):
            commands.append(args[0])
            if args[0] == "objcopy":
                paths.append(Path(args[-1]))
            return real_run(args, **kwargs)

        def open_raw(path, flags, *args, **kwargs):
            if paths and Path(path) == paths[-1]:
                path = Path(path)
                before = path.lstat()
                original = path.with_name("original.bin")
                payload = path.read_bytes()
                path.rename(original)
                path.write_bytes(payload)
                self.assertEqual(original.stat().st_ino, before.st_ino)
                self.assertEqual(path.read_bytes(), payload)
                self.assertNotEqual(path.stat().st_ino, before.st_ino)
                fd = real_open(path, flags, *args, **kwargs)
                opened.append(fd)
                metadata = os.fstat(fd)
                self.assertTrue(stat.S_ISREG(metadata.st_mode))
                self.assertEqual(metadata.st_nlink, 1)
                self.assertEqual(metadata.st_size, before.st_size)
                self.assertNotEqual(metadata.st_ino, before.st_ino)
                return fd
            return real_open(path, flags, *args, **kwargs)

        def read(fd, size):
            if opened and fd == opened[-1] and not closed:
                reads.append(fd)
            return real_read(fd, size)

        def close(fd):
            result = real_close(fd)
            if opened and fd == opened[-1] and not closed:
                closed.append(fd)
            return result

        with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
             patch("check_moffs_bytes.os.open", side_effect=open_raw), \
             patch("check_moffs_bytes.os.read", side_effect=read), \
             patch("check_moffs_bytes.os.close", side_effect=close):
            with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                verify(forms())
        self.assertEqual(commands, ["as", "objcopy"])
        self.assertEqual(len(opened), 1)
        self.assertEqual(closed, opened)
        self.assertEqual(reads, [])
        self.assertEqual(len(paths), 1)
        self.assertFalse(paths[0].parent.exists())
        verify(forms())

    def test_raw_in_place_metadata_changes_at_open_never_read(self):
        import os
        import stat
        import subprocess
        from pathlib import Path
        if os.name != "posix":
            self.skipTest("POSIX inode identity required")
        real_run, real_open, real_read, real_close = subprocess.run, os.open, os.read, os.close
        for kind in ("mode", "size", "same-size-content", "mtime"):
            with self.subTest(kind=kind):
                commands, paths, opened, closed, reads = [], [], [], [], []

                def run(args, **kwargs):
                    commands.append(args[0])
                    if args[0] == "objcopy":
                        paths.append(Path(args[-1]))
                    return real_run(args, **kwargs)

                def open_raw(path, flags, *args, **kwargs):
                    if not paths or Path(path) != paths[-1]:
                        return real_open(path, flags, *args, **kwargs)
                    path = Path(path)
                    before = path.lstat()
                    if kind == "mode":
                        path.chmod(stat.S_IMODE(before.st_mode) ^ stat.S_IXUSR)
                    elif kind == "size":
                        with path.open("ab") as stream:
                            stream.write(b"\x00")
                    elif kind == "same-size-content":
                        payload = path.read_bytes()
                        changed = bytes([payload[0] ^ 1]) + payload[1:]
                        path.write_bytes(changed)
                        os.utime(path, ns=(before.st_atime_ns, 1_000_000_000))
                        self.assertEqual(path.read_bytes(), changed)
                    else:
                        os.utime(path, ns=(before.st_atime_ns, 1_000_000_000))
                    fd = real_open(path, flags, *args, **kwargs)
                    opened.append(fd)
                    after = os.fstat(fd)
                    self.assertTrue(stat.S_ISREG(after.st_mode))
                    self.assertEqual((after.st_dev, after.st_ino, after.st_nlink),
                                     (before.st_dev, before.st_ino, before.st_nlink))
                    self.assertEqual(after.st_size, before.st_size + (kind == "size"))
                    if kind == "mode":
                        self.assertNotEqual(after.st_mode, before.st_mode)
                    if kind in ("same-size-content", "mtime"):
                        self.assertNotEqual(after.st_mtime_ns, before.st_mtime_ns)
                    return fd

                def read(fd, size):
                    if opened and fd == opened[-1] and not closed:
                        reads.append(fd)
                    return real_read(fd, size)

                def close(fd):
                    result = real_close(fd)
                    if opened and fd == opened[-1] and not closed:
                        closed.append(fd)
                    return result

                with patch("check_moffs_bytes.subprocess.run", side_effect=run), \
                     patch("check_moffs_bytes.os.open", side_effect=open_raw), \
                     patch("check_moffs_bytes.os.read", side_effect=read), \
                     patch("check_moffs_bytes.os.close", side_effect=close):
                    with self.assertRaisesRegex(ValueError, "raw output changed or could not be opened"):
                        verify(forms())
                self.assertEqual(commands, ["as", "objcopy"])
                self.assertEqual(len(opened), 1)
                self.assertEqual(closed, opened)
                self.assertEqual(reads, [])
                self.assertEqual(len(paths), 1)
                self.assertFalse(paths[0].parent.exists())
                verify(forms())
