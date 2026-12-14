# SPDX-License-Identifier: GPL-3.0-or-later
"""CLI framing failures must never publish a partial decoded module."""
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from tools.isa.spirv_decode import MAGIC

ROOT = Path(__file__).resolve().parents[2]


class SpirvCliAtomicOutputTests(unittest.TestCase):
    def test_output_is_atomic_on_late_framing_and_catalog_failures(self):
        record = {"opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid"}
        valid_catalog = json.dumps({"instructions": [record]}).encode()
        with TemporaryDirectory() as work:
            catalog = Path(work) / "catalog.json"
            binary = Path(work) / "module.spv"
            def invoke(catalog_bytes, module_bytes):
                catalog.write_bytes(catalog_bytes)
                binary.write_bytes(module_bytes)
                return subprocess.run(
                    [sys.executable, "-m", "tools.isa.spirv_decode", "--catalog",
                     str(catalog), str(binary)], cwd=ROOT, capture_output=True,
                    timeout=15, check=False,
                )

            for prefix, order in (("<", "little"), (">", "big")):
                good = struct.pack(prefix + "8I", MAGIC, 0x00010600, 71, 3, 0,
                                   0x00020013, 1, 0x0001CDEF)
                with self.subTest(order=order, case="success"):
                    result = invoke(valid_catalog, good)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stderr, b"")
                    decoded = json.loads(result.stdout)
                    self.assertEqual(decoded["byte_order"], order)
                    self.assertEqual([x["catalog_id"] for x in decoded["instructions"]],
                                     ["spirv:opcode:19", None])
                for name, bad_catalog, bad_module, diagnostic in (
                    ("zero late word count", valid_catalog, good + struct.pack(prefix + "I", 19), b"word count"),
                    ("truncated late instruction", valid_catalog, good + struct.pack(prefix + "I", 0x00020013), b"word count"),
                    ("duplicate record", json.dumps({"instructions": [record, record]}).encode(), good, b"duplicate"),
                    ("duplicate JSON key", b'{"instructions":[],"instructions":[]}', good, b"duplicate JSON object key"),
                    ("non UTF-8", b'\xff', good, b"not UTF-8"),
                ):
                    with self.subTest(order=order, case=name):
                        result = invoke(bad_catalog, bad_module)
                        self.assertEqual(result.returncode, 1, result.stderr)
                        self.assertEqual(result.stdout, b"")
                        self.assertTrue(result.stderr.startswith(b"SPIR-V decode error:"), result.stderr)
                        self.assertIn(diagnostic, result.stderr)
                        self.assertNotIn(b"Traceback", result.stderr)


if __name__ == "__main__":
    unittest.main()
