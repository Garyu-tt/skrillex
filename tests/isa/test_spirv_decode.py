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

    def test_unsigned_opcode_and_header_boundaries(self):
        records = [
            {"opcode": 0, "id": "spirv:opcode:0", "opname": "OpNop"},
            {"opcode": 65535, "id": "spirv:opcode:65535", "opname": "OpSynthetic"},
        ]
        for entries in (records, list(reversed(records))):
            opcodes = catalog_opcodes({"instructions": entries})
            for prefix, order in (("<", "little"), (">", "big")):
                with self.subTest(prefix=prefix, entries=entries):
                    data = bytearray(module(0x00010000, 0x0002FFFF, 0xFFFFFFFF,
                                            prefix=prefix, bound=0xFFFFFFFF))
                    struct.pack_into(prefix + "I", data, 8, 0xFFFFFFFF)
                    result = decode_module(bytes(data), opcodes)
                    self.assertEqual((result.byte_order, result.generator, result.id_bound),
                                     (order, 0xFFFFFFFF, 0xFFFFFFFF))
                    first, last = result.instructions
                    self.assertEqual((first.byte_offset, first.word_count, first.opcode,
                                      first.catalog_id, first.operand_words),
                                     (20, 1, 0, "spirv:opcode:0", ()))
                    self.assertEqual((last.byte_offset, last.word_count, last.opcode,
                                      last.catalog_id, last.operand_words),
                                     (24, 2, 65535, "spirv:opcode:65535", (0xFFFFFFFF,)))

    def test_catalog_duplicates_are_rejected(self):
        record = {"opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid"}
        with self.assertRaises(SpirvFormatError):
            catalog_opcodes({"instructions": [record, record]})


if __name__ == "__main__":
    unittest.main()
