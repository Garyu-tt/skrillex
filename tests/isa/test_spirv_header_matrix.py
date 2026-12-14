# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, decode_module
from tools.isa.spirv_model import SpirvFormatError


class SpirvHeaderMatrixTests(unittest.TestCase):
    def test_every_version_byte_value(self):
        # Framing only: an empty instruction stream need not be a valid shader.
        for prefix, order in (("<", "little"), (">", "big")):
            for major in range(256):
                for minor in range(256):
                    version = (major << 16) | (minor << 8)
                    data = struct.pack(prefix + "5I", MAGIC, version, 0xFEDCBA98, 1, 0)
                    with self.subTest(order=order, major=major, minor=minor):
                        if major == 1 and minor <= 6:
                            result = decode_module(data, {})
                            self.assertEqual((result.byte_order, result.version_major,
                                              result.version_minor, result.generator,
                                              result.id_bound, result.instructions),
                                             (order, 1, minor, 0xFEDCBA98, 1, ()))
                        else:
                            with self.assertRaisesRegex(SpirvFormatError, "version word"):
                                decode_module(data, {})

    def test_reserved_version_bytes_and_schema_bits(self):
        for prefix in ("<", ">"):
            for minor in range(7):
                version = 0x00010000 | (minor << 8)
                for reserved in range(1, 256):
                    for shift in (0, 24):
                        with self.subTest(prefix=prefix, minor=minor, reserved=reserved, shift=shift):
                            data = struct.pack(prefix + "5I", MAGIC, version | (reserved << shift), 0, 1, 0)
                            with self.assertRaisesRegex(SpirvFormatError, "version word"):
                                decode_module(data, {})
                for bit in range(32):
                    with self.subTest(prefix=prefix, minor=minor, schema_bit=bit):
                        data = struct.pack(prefix + "5I", MAGIC, version, 0, 1, 1 << bit)
                        with self.assertRaisesRegex(SpirvFormatError, "zero schema"):
                            decode_module(data, {})
                for bound in (0, 1, 0x80000000, 0xFFFFFFFF):
                    with self.subTest(prefix=prefix, minor=minor, bound=bound):
                        data = struct.pack(prefix + "5I", MAGIC, version, 0, bound, 0)
                        if bound == 0:
                            with self.assertRaisesRegex(SpirvFormatError, "nonzero id bound"):
                                decode_module(data, {})
                        else:
                            self.assertEqual(decode_module(data, {}).id_bound, bound)
