# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, decode_module
from tools.isa.spirv_model import SpirvFormatError


class SpirvHeaderMatrixTests(unittest.TestCase):
    def test_version_byte_domains(self):
        for prefix, order in (("<", "little"), (">", "big")):
            for shift in (0, 8, 16, 24):
                for value in range(256):
                    version = (0x00010600 & ~(0xFF << shift)) | (value << shift)
                    with self.subTest(order=order, shift=shift, value=value):
                        data = struct.pack(prefix + "5I", MAGIC, version,
                                           0xFEDCBA98, 1, 0)
                        valid = (value <= 6 if shift == 8 else
                                 value == (1 if shift == 16 else 0))
                        if valid:
                            result = decode_module(data, {})
                            self.assertEqual((result.byte_order, result.version_major,
                                              result.version_minor, result.generator,
                                              result.id_bound, result.instructions),
                                             (order, 1, value if shift == 8 else 6,
                                              0xFEDCBA98, 1, ()))
                        else:
                            with self.assertRaisesRegex(SpirvFormatError,
                                                        "unsupported SPIR-V version"):
                                decode_module(data, {})

    def test_header_word_bit_domains_and_retry(self):
        for prefix in ("<", ">"):
            for bit in range(32):
                value = 1 << bit
                with self.subTest(prefix=prefix, bit=bit):
                    data = struct.pack(prefix + "5I", MAGIC, 0x00010000,
                                       value, value, 0)
                    result = decode_module(data, {})
                    self.assertEqual((result.generator, result.id_bound), (value, value))
                    for bound, schema in ((0, 0), (1, value)):
                        with self.assertRaisesRegex(SpirvFormatError, "nonzero id bound"):
                            decode_module(struct.pack(prefix + "5I", MAGIC,
                                          0x00010000, value, bound, schema), {})
                    self.assertEqual(decode_module(data, {}), result)
