# SPDX-License-Identifier: GPL-3.0-or-later
"""Resource-limit regressions for framing, not SPIR-V semantic validation."""
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, decode_module
from tools.isa.spirv_model import SpirvFormatError


class SpirvDecodeLimitTests(unittest.TestCase):
    def test_exact_instruction_count_limit_in_both_byte_orders(self):
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                header = struct.pack(prefix + "5I", MAGIC, 0x00010600, 0, 1, 0)
                nop = struct.pack(prefix + "I", 1 << 16)
                data = header + nop * 100_000
                decoded = decode_module(data, {})
                self.assertEqual(len(decoded.instructions), 100_000)
                self.assertEqual(decoded.instructions[-1].byte_offset, len(data) - 4)
                self.assertEqual(decoded.instructions[-1].operand_words, ())
                with self.assertRaisesRegex(SpirvFormatError, "instruction limit"):
                    decode_module(data + nop, {})

    def test_exact_module_byte_limit_in_both_byte_orders(self):
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                header = struct.pack(prefix + "5I", MAGIC, 0x00010600, 0, 1, 0)
                # Large synthetic instructions isolate the byte limit from the
                # instruction-count limit. Unknown opcodes are legal to frame.
                remaining = (4 * 1024 * 1024 - len(header)) // 4
                chunks = [header]
                while remaining:
                    count = min(remaining, 0xFFFF)
                    chunks.append(struct.pack(prefix + "I", (count << 16) | 0xFFFF)
                                  + bytes(4 * (count - 1)))
                    remaining -= count
                data = b"".join(chunks)
                self.assertEqual(len(data), 4 * 1024 * 1024)
                decoded = decode_module(data, {})
                self.assertEqual(len(decoded.instructions), len(chunks) - 1)
                last = decoded.instructions[-1]
                self.assertEqual(last.byte_offset + 4 * last.word_count, len(data))
                self.assertEqual(len(last.operand_words), last.word_count - 1)
                self.assertIsNone(last.catalog_id)
                with self.assertRaisesRegex(SpirvFormatError, "byte limit"):
                    decode_module(data + struct.pack(prefix + "I", 1 << 16), {})


if __name__ == "__main__":
    unittest.main()
