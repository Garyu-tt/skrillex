# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic token-index contract, not a claim of legal x86 encodings."""
import itertools
import unittest

from tools.isa.xed_model import _parse_pattern


class ImmediateTokenTests(unittest.TestCase):
    def test_exact_tokens_preserve_order_and_ignore_near_matches(self):
        rules = {
            "UIMM8()": (0, (8, 8, 8)), "UIMM8_1()": (1, (8, 8, 8)),
            "SIMM8()": (0, (8, 8, 8)), "SE_IMM8()": (0, (8, 8, 8)),
            "UIMM16()": (0, (16, 16, 16)), "UIMM32()": (0, (32, 32, 32)),
            "UIMMv()": (0, (16, 32, 64)), "SIMMz()": (0, (16, 32, 32)),
        }
        for first, second in itertools.product(rules, repeat=2):
            with self.subTest(first=first, second=second):
                raw = f"0x90 {first} X{first} {second} {second}X ONE()"
                expected = [
                    {"rule": rule, "slot": rules[rule][0],
                     "bits_by_operand_size": dict(zip(("16", "32", "64"), rules[rule][1]))}
                    for rule in (first, second)
                ]
                self.assertEqual(_parse_pattern(raw)["explicit_immediate_reads"], expected)
                self.assertEqual(_parse_pattern(f"X{first} {second}X ONE()")
                                 ["explicit_immediate_reads"], [])
