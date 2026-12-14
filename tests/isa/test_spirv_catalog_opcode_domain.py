# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic framing-only coverage of the decoder's entire opcode domain."""
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, catalog_opcodes, decode_module
from tools.isa.spirv_model import SpirvFormatError


class SpirvCatalogOpcodeDomainTests(unittest.TestCase):
    def test_complete_synthetic_opcode_inventory_in_both_byte_orders(self):
        # The names are synthetic: framing and annotation do not imply ISA validity.
        entries = [{"opcode": opcode, "id": f"spirv:opcode:{opcode}",
                    "opname": f"OpSynthetic{opcode}"} for opcode in range(65536)]
        opcodes = catalog_opcodes({"instructions": list(reversed(entries))})
        self.assertEqual(len(opcodes), 65536)
        for prefix, order in (("<", "little"), (">", "big")):
            with self.subTest(order=order):
                words = [MAGIC, 0x00010600, 0, 1, 0]
                words.extend(0x10000 | opcode for opcode in range(65536))
                decoded = decode_module(struct.pack(f"{prefix}{len(words)}I", *words), opcodes)
                self.assertEqual(decoded.byte_order, order)
                self.assertEqual(len(decoded.instructions), len(entries))
                for opcode, instruction in enumerate(decoded.instructions):
                    entry = entries[opcode]
                    self.assertEqual((instruction.byte_offset, instruction.word_count,
                                      instruction.opcode, instruction.catalog_id,
                                      instruction.opname, instruction.operand_words),
                                     (20 + 4 * opcode, 1, opcode, entry["id"], entry["opname"], ()))
        with self.assertRaises(SpirvFormatError):
            catalog_opcodes({"instructions": entries + [entries[0]]})

    def test_catalog_opcode_requires_exact_type_range_and_canonical_id(self):
        invalid = [(-1, "spirv:opcode:-1"), (65536, "spirv:opcode:65536"),
                   (True, "spirv:opcode:True"), (False, "spirv:opcode:False"),
                   (1.0, "spirv:opcode:1.0"), ("1", "spirv:opcode:1"),
                   (1, "spirv:opcode:01"), (0, "spirv:opcode:1"),
                   (65535, "spirv:opcode:-1")]
        for opcode, identifier in invalid:
            with self.subTest(opcode=opcode, identifier=identifier), self.assertRaises(SpirvFormatError):
                catalog_opcodes({"instructions": [{"opcode": opcode, "id": identifier,
                                                  "opname": "OpSynthetic"}]})
        self.assertEqual(catalog_opcodes({"instructions": []}), {})


if __name__ == "__main__":
    unittest.main()
