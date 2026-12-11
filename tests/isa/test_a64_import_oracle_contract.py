# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic producer/consumer contract; not physical A57 qualification."""
import copy
from contextlib import redirect_stdout
from io import StringIO
import unittest
from tools.isa.import_a64 import fixed_bits, inventory
from check_a64_alu_catalog import cases, verify


def encoding(start, width, pattern, advisory):
    return {"values": [{"range": {"start": start, "width": width},
                        "value": {"value": pattern}, "should_be_mask": {"value": advisory}}]}


class ImportOracleContract(unittest.TestCase):
    def test_range_and_pattern_types(self):
        bad = [encoding(v, 1, "'1'", "'0'") for v in (True, False, 0.0, 0.5, "0", None, [], {})]
        bad += [encoding(0, v, "'1'", "'0'") for v in (True, False, 1.0, 1.5, "1", None, [], {})]
        bad += [encoding(0, 1, v, "'0'") for v in (None, 1, True, [], {})]
        bad += [encoding(0, 1, "'1'", v) for v in (None, 1, True, [], {})]
        for case in bad:
            with self.subTest(case=case), self.assertRaisesRegex(ValueError, "invalid A64 encoding range or bit pattern"):
                fixed_bits([case])
        for start in range(32):
            for width in range(1, 33 - start):
                mask = ((1 << width) - 1) << start
                for digit, soft, expected in (("1", "0", mask), ("x", "0", 0), ("1", "1", 0)):
                    with self.subTest(start=start, width=width, digit=digit, soft=soft):
                        self.assertEqual(fixed_bits([encoding(start, width, "'" + digit * width + "'", "'" + soft * width + "'")]),
                                         {"mask": expected, "value": expected})

    def test_inventory_output_is_consumable_and_every_fixed_bit_is_checked(self):
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        leaves = [{"_type": "Instruction.Instruction", "name": name,
                   "encoding": encoding(0, 32, f"'{word:032b}'", "'" + "0" * 32 + "'")}
                  for (name, _), word in zip(cases(), words, strict=True)]
        doc = {"_type": "Instruction.Instructions", "instructions": [
            {"_type": "Instruction.InstructionSet", "name": "A64", "read_width": 32, "children": leaves}]}
        catalog = inventory(doc, {})
        self.assertEqual(catalog, inventory(doc, {}))
        self.assertEqual(catalog["entry_count"], 10)
        code = b"".join(word.to_bytes(4, "little") for word in words)
        with redirect_stdout(StringIO()):
            verify(catalog, code, code)
            for index, (name, _) in enumerate(cases()):
                for bit in range(32):
                    corrupt = list(words)
                    corrupt[index] ^= 1 << bit
                    data = b"".join(word.to_bytes(4, "little") for word in corrupt)
                    with self.subTest(name=name, bit=bit), self.assertRaisesRegex(ValueError, name):
                        verify(catalog, data, data)
                excluded = copy.deepcopy(doc)
                excluded["instructions"][0]["children"][index]["condition"] = {"_type": "AST.Bool", "value": False}
                with self.subTest(excluded=name), self.assertRaisesRegex(ValueError, name):
                    verify(inventory(excluded, {}), code, code)
            verify(catalog, code, code)
