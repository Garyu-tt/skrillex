# SPDX-License-Identifier: GPL-3.0-or-later
"""Framing and sparse catalog identity, not SPIR-V semantic validation."""
import struct
import unittest

from tools.isa.spirv_decode import catalog_opcodes, decode_module


class SpirvOpcodeAnnotationTests(unittest.TestCase):
    def test_all_wire_opcodes_with_sparse_catalog_in_both_byte_orders(self):
        # A synthetic sparse catalog: every 257th opcode, plus sign/byte
        # boundaries. Unknown neighbors must never inherit an annotation.
        known = set(range(0, 65536, 257)) | {255, 256, 32767, 32768, 65535}
        catalog = {"instructions": [
            {"opcode": op, "id": f"spirv:opcode:{op}", "opname": f"OpSynthetic{op}"}
            for op in sorted(known, reverse=True)
        ]}
        opcodes = catalog_opcodes(catalog)
        words = [0x07230203, 0x00010600, 0xFEDCBA98, 0xFFFFFFFF, 0]
        expected = []
        for op in range(65536):
            # Some operand words look like instruction headers; they must
            # remain operands, not accidentally enter the opcode stream.
            operands = ((), (0x80000000 | op,), (0x0001FFFF, 0xFFFFFFFF))[op % 3]
            count = 1 + len(operands)
            expected.append((len(words) * 4, count, op, operands))
            words.extend(((count << 16) | op, *operands))
        for prefix, order in (("<", "little"), (">", "big")):
            with self.subTest(byte_order=order):
                data = struct.pack(f"{prefix}{len(words)}I", *words)
                result = decode_module(data, opcodes)
                self.assertEqual((result.byte_order, result.version_major, result.version_minor,
                                  result.generator, result.id_bound),
                                 (order, 1, 6, 0xFEDCBA98, 0xFFFFFFFF))
                self.assertEqual(len(result.instructions), len(expected))
                for ins, frame in zip(result.instructions, expected):
                    self.assertEqual((ins.byte_offset, ins.word_count, ins.opcode,
                                      ins.operand_words), frame)
                    op = frame[2]
                    identity = ((f"spirv:opcode:{op}", f"OpSynthetic{op}")
                                if op in known else (None, None))
                    self.assertEqual((ins.catalog_id, ins.opname), identity, f"opcode {op}")


if __name__ == "__main__":
    unittest.main()
