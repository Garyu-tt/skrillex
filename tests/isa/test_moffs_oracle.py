# SPDX-License-Identifier: GPL-3.0-or-later
"""Regress malformed moffs metadata before invoking an assembler."""
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify


def forms():
    return [{"id": f"fixture-{opcode:02x}", "iclass": "MOV", "patterns": [{
        "literal_bytes": [f"0x{opcode:02x}"], "explicit_immediate_reads": [],
        "tokens": [f"0x{opcode:02x}", "MEMDISPv()"],
        "moffs_bits_by_address_size": {"16": 16, "32": 32, "64": 64},
    }]} for opcode in range(0xa0, 0xa4)]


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

    def test_token_width_and_shape_fail_before_assembler(self):
        for tokens in ([], ["MODRM()"], ["OTHER_MEMDISPv()"],
                       "MEMDISPv()", {"MEMDISPv()": True}, ["MEMDISPv()", 42], None):
            with self.subTest(tokens=tokens):
                catalog = forms()
                catalog[0]["patterns"][0]["tokens"] = tokens
                with patch("check_moffs_bytes.subprocess.run") as run:
                    with self.assertRaises(ValueError):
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
