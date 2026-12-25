# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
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


    def test_cli_json_from_external_cwd_in_both_byte_orders(self):
        script = Path(__file__).resolve().parents[2] / "tools/isa/spirv_decode.py"
        with TemporaryDirectory(prefix="spirv decode ") as work:
            root = Path(work)
            catalog = root / "catalog.json"
            catalog.write_text(json.dumps({"instructions": [{
                "opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid",
            }]}), encoding="utf-8")
            original = catalog.read_bytes()
            for prefix, order in (("<", "little"), (">", "big")):
                with self.subTest(order=order):
                    target = root / "module.spv"
                    data = module(0x00020013, 1, 0x0001CDEF, prefix=prefix)
                    target.write_bytes(data)
                    args = [sys.executable, str(script), "--catalog", str(catalog), str(target)]
                    result = subprocess.run(args, cwd=root, capture_output=True, text=True,
                                            timeout=15, check=True)
                    self.assertEqual(result.stderr, "")
                    decoded = json.loads(result.stdout)
                    self.assertEqual(decoded["byte_order"], order)
                    self.assertEqual(decoded["instructions"], [
                        {"byte_offset": 20, "word_count": 2, "opcode": 19,
                         "catalog_id": "spirv:opcode:19", "opname": "OpTypeVoid",
                         "operand_words": [1]},
                        {"byte_offset": 28, "word_count": 1, "opcode": 0xCDEF,
                         "catalog_id": None, "opname": None, "operand_words": []},
                    ])
                    self.assertEqual(target.read_bytes(), data)
                    self.assertEqual(catalog.read_bytes(), original)

    def test_catalog_duplicates_are_rejected(self):
        record = {"opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid"}
        with self.assertRaises(SpirvFormatError):
            catalog_opcodes({"instructions": [record, record]})


if __name__ == "__main__":
    unittest.main()
