# SPDX-License-Identifier: GPL-3.0-or-later
"""The immediate-byte oracle must not trust detached normalized alternatives."""
from copy import deepcopy
import unittest

from check_immediate_bytes import validate_pattern_sources


def catalog():
    return [{
        "id": "xed:synthetic",
        "fields": {"PATTERN": ["0x0F 0x78 UIMM8() UIMM8_1()", "0x0F 0x79"]},
        "patterns": [
            {"raw": "0x0F 0x78 UIMM8() UIMM8_1()",
             "tokens": ["0x0F", "0x78", "UIMM8()", "UIMM8_1()"],
             "literal_bytes": ["0X0F", "0X78"]},
            {"raw": "0x0F 0x79", "tokens": ["0x0F", "0x79"],
             "literal_bytes": ["0X0F", "0X79"]},
        ],
    }]


class ImmediatePatternSourcesTests(unittest.TestCase):
    def test_matching_patterns(self):
        for forms in (catalog(), [], [{"id": "empty", "fields": {}, "patterns": []}],
                      [{"id": "empty", "fields": {"PATTERN": []}, "patterns": []}]):
            with self.subTest(forms=forms):
                validate_pattern_sources(forms)

    def test_detached_alternatives(self):
        mutations = (
            lambda f: f.pop("fields"),
            lambda f: f["fields"].pop("PATTERN"),
            lambda f: f["fields"].update(PATTERN="0x0F"),
            lambda f: f["fields"]["PATTERN"].__setitem__(0, None),
            lambda f: f["patterns"].pop(),
            lambda f: f["patterns"].append(deepcopy(f["patterns"][0])),
            lambda f: f["patterns"].reverse(),
            lambda f: f["patterns"].__setitem__(0, None),
            lambda f: f["patterns"][0].update(raw="0x0F 0x78"),
            lambda f: f["patterns"][0].update(tokens=["0x0F", "0x78"]),
            lambda f: f["patterns"][0].update(raw="0x0F 0x78", tokens=["0x0F", "0x78"]),
            lambda f: f["patterns"][0].update(literal_bytes=["0X0F", "0X79"]),
            lambda f: f["patterns"][0].pop("literal_bytes"),
            lambda f: f["patterns"][0].pop("tokens"),
            lambda f: f.update(patterns={}),
        )
        for index, mutate in enumerate(mutations):
            with self.subTest(index=index):
                forms = catalog()
                mutate(forms[0])
                with self.assertRaisesRegex(ValueError, "source pattern"):
                    validate_pattern_sources(forms)

    def test_invalid_catalog_containers(self):
        for forms in (None, {}, [None]):
            with self.subTest(forms=forms):
                with self.assertRaises(ValueError):
                    validate_pattern_sources(forms)
