# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise immediate rule provenance independently of the byte fixtures."""
import unittest

from check_immediate_bytes import validate_read_provenance


class ImmediateReadProvenanceTests(unittest.TestCase):
    def test_all_direct_rules_and_unindexed_tokens(self):
        rules = ["UIMM8()", "UIMM8_1()", "SIMM8()", "SE_IMM8()",
                 "UIMM16()", "UIMM32()", "UIMMv()", "SIMMz()"]
        patterns = [{"raw": "0x80 " + rule, "explicit_immediate_reads": [{"rule": rule}]}
                    for rule in rules]
        patterns.append({"raw": "ONE() BRDISP8() UIMM8_extra()", "explicit_immediate_reads": []})
        patterns.append({"raw": "UIMM16() UIMM8_1()", "explicit_immediate_reads": [
            {"rule": "UIMM16()"}, {"rule": "UIMM8_1()"}]})
        validate_read_provenance([{"id": "synthetic", "patterns": patterns}])

    def test_reject_missing_extra_reordered_and_equal_width_substitution(self):
        for raw, reads in [
            ("UIMM8()", []),
            ("ONE()", [{"rule": "UIMM8()"}]),
            ("UIMM8()", [{"rule": "SIMM8()"}]),
            ("UIMM8()", [{"rule": "SE_IMM8()"}]),
            ("UIMM16() UIMM8_1()", [{"rule": "UIMM8_1()"}, {"rule": "UIMM16()"}]),
            ("UIMM8()", [{"rule": "UIMM8()"}, {"rule": "UIMM8()"}]),
            ("UIMM8()", [{}]),
            ("UIMM8()", ["UIMM8()"]),
            ("ONE()", {}),
        ]:
            with self.subTest(raw=raw, reads=reads), self.assertRaisesRegex(ValueError, "synthetic alternative 1"):
                validate_read_provenance([{"id": "synthetic", "patterns": [
                    {"raw": "ONE()", "explicit_immediate_reads": []},
                    {"raw": raw, "explicit_immediate_reads": reads},
                ]}])
