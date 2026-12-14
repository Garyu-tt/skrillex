# SPDX-License-Identifier: GPL-3.0-or-later
import copy
import unittest

from check_immediate_bytes import validate_read_provenance


class ImmediateRuleLayoutTests(unittest.TestCase):
    def test_all_direct_rules_have_exact_slots_and_widths(self):
        rows = [
            ("UIMM8()", 0, (8, 8, 8)), ("UIMM8_1()", 1, (8, 8, 8)),
            ("SIMM8()", 0, (8, 8, 8)), ("SE_IMM8()", 0, (8, 8, 8)),
            ("UIMM16()", 0, (16, 16, 16)), ("UIMM32()", 0, (32, 32, 32)),
            ("UIMMv()", 0, (16, 32, 64)), ("SIMMz()", 0, (16, 32, 32)),
        ]
        for rule, slot, widths in rows:
            read = {"rule": rule, "slot": slot,
                    "bits_by_operand_size": dict(zip(("16", "32", "64"), widths))}
            forms = [{"id": "synthetic:unselected", "patterns": [
                {"raw": rule, "explicit_immediate_reads": [read]}]}]
            validate_read_provenance(forms)
            for key in ("16", "32", "64"):
                for value in (8, 16, 32, 64, True, float(read["bits_by_operand_size"][key])):
                    if type(value) is int and value == read["bits_by_operand_size"][key]:
                        continue
                    with self.subTest(rule=rule, key=key, value=value):
                        bad = copy.deepcopy(forms)
                        bad[0]["patterns"][0]["explicit_immediate_reads"][0]["bits_by_operand_size"][key] = value
                        with self.assertRaisesRegex(ValueError, "wrong immediate layout"):
                            validate_read_provenance(bad)
            for value in (1 - slot, bool(slot), float(slot), None):
                with self.subTest(rule=rule, slot=value):
                    bad = copy.deepcopy(forms)
                    bad[0]["patterns"][0]["explicit_immediate_reads"][0]["slot"] = value
                    with self.assertRaisesRegex(ValueError, "wrong immediate layout"):
                        validate_read_provenance(bad)
            for mode in ("missing", "extra"):
                with self.subTest(rule=rule, mode=mode):
                    bad = copy.deepcopy(forms)
                    widths_map = bad[0]["patterns"][0]["explicit_immediate_reads"][0]["bits_by_operand_size"]
                    if mode == "missing":
                        del widths_map["64"]
                    else:
                        widths_map["128"] = 8
                    with self.assertRaisesRegex(ValueError, "wrong immediate layout"):
                        validate_read_provenance(bad)
