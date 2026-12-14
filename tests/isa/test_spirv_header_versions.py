# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, decode_module
from tools.isa.spirv_model import SpirvFormatError


class SpirvHeaderVersionTests(unittest.TestCase):
    def test_version_bytes_and_reserved_bits_in_both_byte_orders(self):
        # Header framing only; this is not a shader validation test.
        invalid = ([major << 16 for major in range(256) if major != 1]
                   + [0x00010000 | (minor << 8) for minor in range(7, 256)]
                   + [0x00010600 | (1 << bit)
                      for bit in (*range(8), *range(24, 32))])
        for prefix, order in (("<", "little"), (">", "big")):
            def decode(version):
                data = struct.pack(prefix + "5I", MAGIC, version, 0xFEDCBA98,
                                   0xFFFFFFFF, 0)
                return decode_module(data, {})

            for version in invalid:
                with self.subTest(order=order, version=hex(version)):
                    with self.assertRaisesRegex(
                        SpirvFormatError, f"^unsupported SPIR-V version word 0x{version:08x}$"
                    ):
                        decode(version)
            for minor in range(7):
                with self.subTest(order=order, minor=minor):
                    result = decode(0x00010000 | (minor << 8))
                    self.assertEqual((result.byte_order, result.version_major,
                                      result.version_minor, result.generator,
                                      result.id_bound, result.instructions),
                                     (order, 1, minor, 0xFEDCBA98, 0xFFFFFFFF, ()))
