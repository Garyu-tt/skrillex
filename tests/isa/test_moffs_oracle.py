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


    def test_moffs_catalog_order_and_unrelated_forms_preserve_byte_oracle(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from itertools import permutations

        for order in permutations(range(4)):
            with self.subTest(order=order):
                catalog = forms()
                # An opcode byte in a different map is not a moffs offset.
                # Non-moffs forms must not participate in the four-form oracle.
                unrelated = {"id": "fixture-push-fs", "iclass": "PUSH", "patterns": [{
                    "literal_bytes": ["0x0f", "0xa0"], "explicit_immediate_reads": [],
                    "tokens": ["0x0f", "0xa0"], "moffs_bits_by_address_size": None,
                }]}
                ordered = [catalog[i] for i in order]
                ordered.insert(2, unrelated)
                output = StringIO()
                with redirect_stdout(output):
                    verify(ordered)
                self.assertEqual(output.getvalue().strip(),
                                 "40 assembler comparisons across 4 MOV moffs forms")
