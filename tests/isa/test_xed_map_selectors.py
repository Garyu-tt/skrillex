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


if __name__ == "__main__":
    unittest.main()
