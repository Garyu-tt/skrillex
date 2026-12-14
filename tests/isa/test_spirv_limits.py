# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, decode_module
from tools.isa.spirv_model import SpirvFormatError


def module(*instructions, prefix="<", version=0x00010600, bound=3, schema=0):
    words = (MAGIC, version, 71, bound, schema) + instructions
    return struct.pack(prefix + "I" * len(words), *words)


class SpirvDecodeLimitTests(unittest.TestCase):
    def test_exact_instruction_limit_and_one_more(self):
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                word = struct.pack(prefix + "I", 0x0001CDEF)
                data = module(prefix=prefix) + word * 100_000
                result = decode_module(data, {})
                self.assertEqual(len(result.instructions), 100_000)
                self.assertEqual(result.instructions[-1].byte_offset, len(data) - 4)
                self.assertEqual(result.instructions[-1].opcode, 0xCDEF)
                with self.assertRaisesRegex(SpirvFormatError, "instruction limit"):
                    decode_module(data + word, {})

    def test_exact_module_byte_limit_and_maximum_word_count(self):
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                # 16 maximum-size instructions and one 11-word instruction,
                # plus the five-word header, occupy exactly 4 MiB.
                large = (struct.pack(prefix + "I", 0xFFFFCDEF)
                         + b"\0" * (4 * 65533)
                         + struct.pack(prefix + "I", 0xFEDCBA98))
                tail = struct.pack(prefix + "11I", 0x000B1234, *range(10))
                data = module(prefix=prefix) + large * 16 + tail
                self.assertEqual(len(data), 4 * 1024 * 1024)
                result = decode_module(data, {})
                self.assertEqual(len(result.instructions), 17)
                for i, instruction in enumerate(result.instructions[:-1]):
                    self.assertEqual(instruction.byte_offset, 20 + i * len(large))
                    self.assertEqual(instruction.word_count, 65535)
                    self.assertEqual(instruction.opcode, 0xCDEF)
                    self.assertEqual(len(instruction.operand_words), 65534)
                    self.assertEqual(instruction.operand_words[-1], 0xFEDCBA98)
                self.assertEqual(result.instructions[-1].byte_offset, len(data) - len(tail))
                self.assertEqual(result.instructions[-1].operand_words, tuple(range(10)))
                with self.assertRaisesRegex(SpirvFormatError, "word count"):
                    decode_module(data[:-4], {})
                with self.assertRaisesRegex(SpirvFormatError, "byte limit"):
                    decode_module(data + struct.pack(prefix + "I", 0x00010000), {})

    def test_late_invalid_word_counts_report_exact_offsets_and_recover(self):
        for prefix in ("<", ">"):
            for preceding in (0, 1, 7, 31):
                data = module(prefix=prefix) + struct.pack(prefix + "3I", 0x00031234, 0xFFFFFFFF, 0x80000000) * preceding
                for count in (0, 2, 65535):
                    with self.subTest(prefix=prefix, preceding=preceding, count=count):
                        tail = struct.pack(prefix + "I", (count << 16) | 0xABCD)
                        with self.assertRaisesRegex(SpirvFormatError,
                                                    rf"word count {count} at byte {len(data)}$"):
                            decode_module(data + tail, {})
                        valid = data + struct.pack(prefix + "I", 0x0001ABCD)
                        result = decode_module(valid, {})
                        self.assertEqual(len(result.instructions), preceding + 1)
                        last = result.instructions[-1]
                        self.assertEqual((last.byte_offset, last.word_count, last.opcode, last.operand_words),
                                         (len(data), 1, 0xABCD, ()))
                        for ins in result.instructions[:-1]:
                            self.assertEqual(ins.operand_words, (0xFFFFFFFF, 0x80000000))
