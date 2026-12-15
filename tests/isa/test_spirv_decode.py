# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from tools.isa.spirv_decode import (MAGIC, MAX_CATALOG_BYTES, MAX_MODULE_BYTES,
                                     catalog_opcodes, decode_module)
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

    def test_cli_rejects_nonregular_and_oversized_inputs(self):
        with TemporaryDirectory() as work:
            root = Path(work)
            catalog = root / "catalog.json"
            binary = root / "module.spv"
            catalog.write_text('{"instructions": []}', encoding="utf-8")
            binary.write_bytes(module())
            def run(c, m):
                return subprocess.run(
                    [sys.executable, "-m", "tools.isa.spirv_decode",
                     "--catalog", str(c), str(m)],
                    cwd=Path(__file__).resolve().parents[2],
                    capture_output=True, text=True, timeout=10,
                )
            self.assertEqual(run(catalog, binary).returncode, 0)
            nonregular = [root]
            if hasattr(os, "mkfifo"):
                fifo = root / "fifo"
                os.mkfifo(fifo)
                nonregular.append(fifo)
            for path in nonregular:
                for c, m, kind in ((path, binary, "catalog"), (catalog, path, "module")):
                    with self.subTest(path=path, kind=kind):
                        result = run(c, m)
                        self.assertEqual(result.returncode, 1, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertIn(f"SPIR-V {kind} must be a regular file", result.stderr)
            for path, limit, kind in ((catalog, MAX_CATALOG_BYTES, "catalog"),
                                      (binary, MAX_MODULE_BYTES, "module")):
                original = path.read_bytes()
                with path.open("wb") as stream:
                    stream.truncate(limit + 1)
                result = run(catalog, binary)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn(f"SPIR-V {kind} exceeds the decoder byte limit", result.stderr)
                path.write_bytes(original)
            self.assertEqual(run(catalog, binary).returncode, 0)


    def test_reader_refuses_inconsistent_descriptor_size_and_closes(self):
        from types import SimpleNamespace
        from unittest.mock import patch
        from tools.isa.spirv_decode import _read_input

        with TemporaryDirectory() as work:
            path = Path(work) / "input"
            data = b"0123456789"
            path.write_bytes(data)
            real_stat, real_close = os.fstat, os.close
            for kind in ("catalog", "module"):
                for reported_size in (len(data) - 1, len(data) + 1):
                    with self.subTest(kind=kind, reported_size=reported_size):
                        def inconsistent_stat(fd):
                            actual = real_stat(fd)
                            return SimpleNamespace(st_mode=actual.st_mode, st_size=reported_size)
                        with patch("tools.isa.spirv_decode.os.fstat", side_effect=inconsistent_stat), \
                             patch("tools.isa.spirv_decode.os.close", wraps=real_close) as close:
                            with self.assertRaisesRegex(SpirvFormatError, "changed or was incompletely read"):
                                _read_input(path, 32, kind)
                            close.assert_called_once()
                            fd = close.call_args.args[0]
                            with self.assertRaises(OSError):
                                real_stat(fd)
                        self.assertEqual(path.read_bytes(), data)
                        self.assertEqual(_read_input(path, 32, kind), data)


if __name__ == "__main__":
    unittest.main()
