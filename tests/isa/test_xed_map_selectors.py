# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression matrix for explicit map aliases in synthetic XED records."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.xed_model import XedFormatError, normalize_record, parse_records

# Independent expected values, not imported from the implementation.
MAPS = ("VMAP0", "V0F", "V0F38", "V0F3A", "MAP4", "MAP5", "MAP6",
        "MAP7", "XMAP8", "XMAP9", "XMAPA")
REVISION = "65b44abb914477fa25fbe78f0dcc6abd4d6586f1"


def normalize(patterns):
    source = "{\nICLASS: SYNTHETIC\n" + "".join(
        f"PATTERN: {pattern}\n" for pattern in patterns
    ) + "}\n"
    return normalize_record(parse_records(source, "map-selectors.txt")[0], REVISION)


class XedMapSelectorTests(unittest.TestCase):
    def test_ordered_map_alias_pairs(self):
        for i, first in enumerate(MAPS):
            for j, second in enumerate(MAPS):
                with self.subTest(first=first, second=second):
                    patterns = ["V0F 0x58", f"{first} 0x58 {second}"]
                    if i == j:
                        rows = normalize(patterns)["patterns"]
                        self.assertEqual([row["explicit_xed_map"] for row in rows], [1, i])
                    else:
                        with self.assertRaisesRegex(XedFormatError, "conflicting XED selectors"):
                            normalize(patterns)

    def test_map_is_independent_of_other_selectors_and_alternatives(self):
        patterns = []
        expected = []
        for opcode_map, alias in enumerate(MAPS):
            for pp, prefix in enumerate(("VNP", "V66", "VF3", "VF2")):
                for vl, length in enumerate(("VL128", "VL256", "VL512")):
                    for w in (0, 1):
                        # These are parser fixtures, not claims of legal encodings.
                        tail = f"0x58 {prefix} {length} W{w} MOD[mm] MOD=3"
                        patterns.extend((f"{alias} {tail}", f"{alias}_extra {tail}"))
                        expected.extend(((opcode_map, pp, vl, w), (None, pp, vl, w)))
        rows = normalize(patterns)["patterns"]
        self.assertEqual(len(rows), len(expected))
        for row, values in zip(rows, expected, strict=True):
            with self.subTest(pattern=row["raw"]):
                self.assertEqual((row["explicit_xed_map"], row["encoded_pp"],
                                  row["explicit_xed_vl"], row["explicit_xed_w"]), values)
                self.assertEqual(row["modrm_domains"]["MOD"], [3])
                self.assertEqual(row["literal_bytes"], ["0X58"])


    def test_map_selectors_are_independent_of_other_pattern_fields(self):
        from itertools import product
        from tools.isa.xed_model import _parse_pattern

        # Synthetic parser combinations, not claims of legal encodings.
        aliases = "VMAP0 V0F V0F38 V0F3A MAP4 MAP5 MAP6 MAP7 XMAP8 XMAP9 XMAPA".split()
        maps = [((), None)] + [((alias, alias), i) for i, alias in enumerate(aliases)]
        widths = [((), None), (("W0", "norexw_prefix"), 0), (("W1", "rexw_prefix"), 1)]
        prefixes = [((), None), (("VNP",), 0), (("V66",), 1), (("VF3",), 2), (("VF2",), 3)]
        lengths = [((), None), (("VL128",), 0), (("VL256",), 1), (("VL512",), 2)]
        for (mt, m), (wt, w), (pt, pp), (lt, vl) in product(maps, widths, prefixes, lengths):
            selectors = mt + wt + pt + lt
            for order in (selectors, selectors[::-1]):
                raw = " ".join(("0x58", "MOD[mm]", "MOD!=3", "REG[rrr]", "RM[nnn]",
                                "XMAPA_extra", "V0F38suffix", *order))
                with self.subTest(raw=raw):
                    pattern = _parse_pattern(raw)
                    self.assertEqual((pattern["explicit_xed_map"], pattern["explicit_xed_w"],
                                      pattern["encoded_pp"], pattern["explicit_xed_vl"]), (m, w, pp, vl))
                    self.assertEqual(pattern["literal_bytes"], ["0X58"])
                    self.assertEqual(pattern["modrm_domains"],
                                     {"MOD": [0, 1, 2], "REG": list(range(8)), "RM": list(range(8))})
        for first, second in (("VMAP0", "V0F"), ("V0F38", "XMAPA")):
            for order in ((first, second), (second, first)):
                raw = " ".join(("W1", "V66", "VL256", *order))
                with self.subTest(raw=raw), self.assertRaisesRegex(XedFormatError, "conflicting"):
                    _parse_pattern(raw)

if __name__ == "__main__":
    unittest.main()
