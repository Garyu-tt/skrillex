# SPDX-License-Identifier: GPL-3.0-or-later
import itertools
import json
import os
from pathlib import Path
import unittest

import static_elf_probe as elf


class StaticProbeTests(unittest.TestCase):
    def test_leaders(self):
        sample = """
00000010 <entry>:
  10: jne   1a <target>
  12: call  400 <outside>
  17: jmp   20 <tail>
  19: nop
  1a: call  *%rax
  1c: ret
  1d: nop
  20: notrack jmp *%rax
  23: nop
  24: endbr64
  28: ret
"""
        count, pcs = elf.leaders(sample.splitlines())
        self.assertEqual(count, 11)
        self.assertEqual(pcs, [0x10, 0x12, 0x17, 0x1A, 0x1C, 0x20, 0x24])

    def test_reject_wrong_input(self):
        with self.assertRaisesRegex(ValueError, "cpio"):
            elf.musl_from_g02(b"wrong")
        with self.assertRaisesRegex(ValueError, "AMD64"):
            elf.disassemble(b"wrong")
        with self.assertRaisesRegex(ValueError, "distinct"):
            elf.window_pressure([1, 1])

    def test_skew_bound_against_exhaustive_assignments(self):
        # All sequences of 0..5 PCs over two two-slot banks, including
        # disconnected components, repeated edges and different insertion orders.
        options = list(itertools.product((0, 1), (2, 3)))
        for n in range(6):
            for edges in itertools.product(options, repeat=n):
                placed = max(len(set(slots)) for slots in itertools.product(*edges))
                greedy, optimal = elf.skew_pressure(edges)
                self.assertEqual(optimal, n - placed)
                self.assertTrue(optimal <= greedy <= n)

    def test_same_page_offset_geometry(self):
        row = elf.window_pressure(elf.patterns()["page4K_same_offset"])
        self.assertEqual(row["original_2"], 1024 - 24 * 2)
        self.assertEqual(row["skew_optimum"], 488)
        self.assertEqual(row["fold10_2"], 0)

    @unittest.skipUnless(os.getenv("G02_DIR"), "local G02 ELF inputs unavailable")
    def test_reproduce_pinned_elf_report(self):
        saved = json.loads(Path(__file__).with_name("static_report.json").read_text())
        self.assertEqual(elf.report(Path(os.environ["G02_DIR"])), saved)


if __name__ == "__main__":
    unittest.main()
