# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest

from tools.isa.spirv_decode import MAGIC, catalog_opcodes, decode_module
from tools.isa.spirv_model import SpirvFormatError


def module(*instructions, prefix="<", version=0x00010600, bound=3, schema=0):
    words = (MAGIC, version, 71, bound, schema) + instructions
    return struct.pack(prefix + "I" * len(words), *words)


class SpirvDecodeTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("spirv-as") and shutil.which("spirv-val"),
                         "requires SPIRV-Tools")
    def test_assembled_compute_module(self):
        source = Path(__file__).with_name("fixtures") / "spirv-compute-empty.spvasm"
        with TemporaryDirectory() as work:
            target = Path(work) / "compute.spv"
            subprocess.run(["spirv-as", "--target-env", "spv1.6", source,
                            "-o", target], check=True)
            subprocess.run(["spirv-val", "--target-env", "spv1.6", target], check=True)
            decoded = decode_module(target.read_bytes(), {})
        self.assertEqual([ins.opcode for ins in decoded.instructions],
                         [17, 14, 15, 16, 19, 33, 54, 248, 253, 56])
        self.assertEqual([ins.byte_offset for ins in decoded.instructions],
                         [20, 28, 40, 60, 84, 92, 104, 124, 132, 136])
        self.assertEqual(decoded.instructions[3].operand_words[1:], (17, 1, 1, 1))

    def test_instruction_boundaries_in_both_byte_orders(self):
        opcodes = catalog_opcodes({"instructions": [{
            "opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid",
        }]})
        for prefix, order in (("<", "little"), (">", "big")):
            result = decode_module(module(0x00020013, 1, 0x0001CDEF, prefix=prefix),
                                   opcodes)
            self.assertEqual((result.byte_order, result.id_bound), (order, 3))
            first, unknown = result.instructions
            self.assertEqual((first.byte_offset, first.opname, first.operand_words),
                             (20, "OpTypeVoid", (1,)))
            self.assertEqual((unknown.byte_offset, unknown.opcode), (28, 0xCDEF))
            self.assertIsNone(unknown.catalog_id)

    def test_malformed_headers_and_instruction_lengths(self):
        for data in (b"", b"X" + module()[1:], module() + b"x",
                     module(version=0x10010600), module(version=0x00010700),
                     module(bound=0), module(schema=1), module(19),
                     module(0x00030013, 1)):
            with self.subTest(data=data), self.assertRaises(SpirvFormatError):
                decode_module(data, {})

    def test_catalog_duplicates_are_rejected(self):
        record = {"opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid"}
        with self.assertRaises(SpirvFormatError):
            catalog_opcodes({"instructions": [record, record]})


    def test_version_word_fields_in_both_byte_orders(self):
        for prefix, order in (("<", "little"), (">", "big")):
            for major in range(256):
                for minor in range(256):
                    version = (major << 16) | (minor << 8)
                    with self.subTest(order=order, version=version):
                        data = module(prefix=prefix, version=version)
                        if major == 1 and minor <= 6:
                            decoded = decode_module(data, {})
                            self.assertEqual((decoded.byte_order, decoded.version_major,
                                              decoded.version_minor), (order, major, minor))
                        else:
                            with self.assertRaisesRegex(SpirvFormatError, "unsupported SPIR-V version"):
                                decode_module(data, {})
            for minor in range(7):
                for bit in (*range(8), *range(24, 32)):
                    version = (1 << 16) | (minor << 8) | (1 << bit)
                    with self.subTest(order=order, version=version):
                        with self.assertRaisesRegex(SpirvFormatError, "unsupported SPIR-V version"):
                            decode_module(module(prefix=prefix, version=version), {})


if __name__ == "__main__":
    unittest.main()
