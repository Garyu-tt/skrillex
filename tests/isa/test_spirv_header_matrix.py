# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, decode_module
from tools.isa.spirv_model import SpirvFormatError


class SpirvHeaderMatrixTests(unittest.TestCase):
    def test_all_supported_versions_preserve_unsigned_header_words(self):
        for prefix, order in (("<", "little"), (">", "big")):
            for minor in range(7):
                for generator, bound in ((0, 1), (0xFEDCBA98, 0xFFFFFFFF)):
                    with self.subTest(order=order, minor=minor, generator=generator):
                        data = struct.pack(prefix + "5I", MAGIC, 0x10000 | minor << 8,
                                           generator, bound, 0)
                        result = decode_module(data, {})
                        self.assertEqual((result.byte_order, result.version_major,
                                          result.version_minor, result.generator,
                                          result.id_bound, result.instructions),
                                         (order, 1, minor, generator, bound, ()))

    def test_reserved_version_bits_and_unsupported_versions(self):
        versions = ([0x10600 | 1 << bit for bit in (*range(8), *range(24, 32))]
                    + [0x00000600, 0x00020000, 0x00010700, 0x0001FF00])
        for prefix in ("<", ">"):
            for version in versions:
                with self.subTest(prefix=prefix, version=version):
                    data = struct.pack(prefix + "5I", MAGIC, version, 0, 1, 0)
                    with self.assertRaisesRegex(SpirvFormatError, "unsupported SPIR-V version"):
                        decode_module(data, {})
                    good = struct.pack(prefix + "5I", MAGIC, 0x10600, 0, 1, 0)
                    self.assertEqual(decode_module(good, {}).version_minor, 6)
