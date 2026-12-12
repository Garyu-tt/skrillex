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

    def test_literal_tokens_match_before_assembler(self):
        for tokens in (["0xa1", "MEMDISPv()"], ["MEMDISPv()"],
                       ["0xa0", "0xa0", "MEMDISPv()"], ["0xa0", "0xff", "MEMDISPv()"]):
            with self.subTest(tokens=tokens):
                catalog = forms()
                catalog[0]["patterns"][0]["tokens"] = tokens
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaisesRegex(ValueError, "moffs literal/token mismatch"):
                        verify(catalog)
                    run.assert_not_called()
        for literal in ("a0", "+0xa0", " 0xa0", "0x0a0", "0x_a0"):
            with self.subTest(literal=literal):
                catalog = forms()
                catalog[0]["patterns"][0]["literal_bytes"] = [literal]
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaisesRegex(ValueError, "invalid moffs literal bytes"):
                        verify(catalog)
                    run.assert_not_called()

    def test_importer_uppercase_literal_matches_source_token(self):
        catalog = forms()
        for form in catalog:
            pattern = form["patterns"][0]
            pattern["literal_bytes"] = [pattern["literal_bytes"][0].upper()]
            pattern["tokens"][0] = "0x" + pattern["tokens"][0][2:].upper()
        verify(catalog)

    def test_assembler_failures_and_corrupted_output_never_pass(self):
        from contextlib import redirect_stdout
        import io
        from pathlib import Path
        import subprocess

        real_run = subprocess.run
        # Fail after one complete case to exercise rejection of stale artifacts.
        for fault in ("as", "objcopy", "short", "extra", "wrong"):
            with self.subTest(fault=fault):
                calls = []
                paths = []
                def run(args, **kwargs):
                    calls.append(args[0])
                    if args[0] == "as":
                        paths.append(Path(args[3]).parent)
                    if len(calls) > 2 and args[0] == fault:
                        raise subprocess.CalledProcessError(1, args)
                    result = real_run(args, **kwargs)
                    if len(calls) == 4 and fault in ("short", "extra", "wrong"):
                        raw = Path(args[-1])
                        data = raw.read_bytes()
                        raw.write_bytes(data[:-1] if fault == "short" else
                                        data + b"\0" if fault == "extra" else
                                        bytes([data[0] ^ 1]) + data[1:])
                    return result
                out = io.StringIO()
                with patch("check_moffs_bytes.subprocess.run", side_effect=run), redirect_stdout(out):
                    with self.assertRaises(subprocess.CalledProcessError if fault in ("as", "objcopy") else ValueError):
                        verify(forms())
                self.assertEqual(calls, ["as", "objcopy", "as"] + ([] if fault == "as" else ["objcopy"]))
                self.assertEqual(out.getvalue(), "")
                self.assertTrue(paths)
                self.assertTrue(all(not path.exists() for path in paths))
        # A fresh invocation must work after all failed ones.
        verify(forms())
