# SPDX-License-Identifier: GPL-3.0-or-later
import struct
import unittest

from tools.isa.spirv_decode import MAGIC, catalog_opcodes, decode_module
from tools.isa.spirv_model import SpirvFormatError


def record(opcode):
    return {"opcode": opcode, "id": f"spirv:opcode:{opcode}",
            "opname": f"OpSynthetic{opcode}"}


class SpirvCatalogLimitTests(unittest.TestCase):
    def test_full_opcode_space_and_one_extra_record(self):
        entries = [record(opcode) for opcode in range(65536)]
        opcodes = catalog_opcodes({"instructions": entries})
        self.assertEqual(len(opcodes), 65536)
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                data = struct.pack(prefix + "8I", MAGIC, 0x00010600, 0, 1, 0,
                                   0x00010000, 0x00018000, 0x0001FFFF)
                result = decode_module(data, opcodes)
                self.assertEqual(
                    [(ins.opcode, ins.catalog_id, ins.opname) for ins in result.instructions],
                    [(n, f"spirv:opcode:{n}", f"OpSynthetic{n}")
                     for n in (0, 32768, 65535)])
        with self.assertRaisesRegex(SpirvFormatError, "instruction inventory"):
            catalog_opcodes({"instructions": entries + [record(0)]})

    def test_invalid_records_and_clean_retry(self):
        invalid = [None, [], {}, record(True), record(False), record(-1),
                   record(65536), record(1.0), record("1"),
                   dict(record(1), id="spirv:opcode:01"),
                   dict(record(1), id="spirv:opcode:2"),
                   dict(record(1), opname=None), dict(record(1), opname="TypeVoid"),
                   record(0)]  # duplicate of the first record
        for entry in invalid:
            with self.subTest(entry=entry):
                with self.assertRaisesRegex(SpirvFormatError, "instruction record|opcode record"):
                    catalog_opcodes({"instructions": [record(0), entry]})
                self.assertEqual(catalog_opcodes({"instructions": [record(0), record(1)]}),
                                 {0: ("spirv:opcode:0", "OpSynthetic0"),
                                  1: ("spirv:opcode:1", "OpSynthetic1")})
