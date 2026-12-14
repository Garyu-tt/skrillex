# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.xed_model import _parse_pattern


class XedImmediateWireOrderTests(unittest.TestCase):
    def test_immediate_reads_preserve_wire_order_with_interleaved_predicates(self):
        # Synthetic parser records, not claims that these are legal encodings.
        for rule, widths in (("UIMM8()", (8, 8, 8)), ("UIMM16()", (16, 16, 16)),
                             ("UIMM32()", (32, 32, 32)), ("UIMMv()", (16, 32, 64)),
                             ("SIMM8()", (8, 8, 8)), ("SIMMz()", (16, 32, 32)),
                             ("SE_IMM8()", (8, 8, 8))):
            for reverse in (False, True):
                with self.subTest(rule=rule, reverse=reverse):
                    expected = [(rule, 0, widths), ("UIMM8_1()", 1, (8, 8, 8))]
                    if reverse:
                        expected.reverse()
                    first, second = (row[0] for row in expected)
                    parsed = _parse_pattern(f"V0F3A V66 W1 {first} MOD[mm] MOD=3 "
                                            f"REG[rrr] RM[nnn] ONE() {second} VL128")
                    reads = parsed["explicit_immediate_reads"]
                    self.assertEqual([(r["rule"], r["slot"], tuple(r["bits_by_operand_size"][k]
                                      for k in ("16", "32", "64"))) for r in reads], expected)
                    self.assertEqual(parsed["explicit_xed_map"], 3)
                    self.assertEqual(parsed["modrm_domains"]["MOD"], [3])
                    self.assertEqual(parsed["encoded_pp"], 1)
                    self.assertEqual(parsed["explicit_xed_w"], 1)
                    self.assertEqual(parsed["explicit_xed_vl"], 0)


if __name__ == "__main__":
    unittest.main()
