# SPDX-License-Identifier: GPL-3.0-or-later
"""Immediate oracle evidence must be all-or-nothing on a late failure."""
from contextlib import redirect_stdout
import io
import shutil
import unittest

from check_immediate_bytes import verify


def catalog():
    def pattern(*widths, opcode=None):
        return {"literal_bytes": [opcode] if opcode else [],
                "explicit_immediate_reads": [
                    {"slot": i, "bits_by_operand_size": dict(zip(("16", "32", "64"), w))}
                    for i, w in enumerate(widths)]}

    def form(identity, *patterns):
        return {"id": "xed:" + identity, "patterns": list(patterns)}

    return [
        form("ddb3af822c76b8b42791b6e0", pattern((16, 16, 16), (8, 8, 8))),
        form("f2dfcdd356a9c8ae6853a054", pattern((8, 8, 8))),
        form("42e563b4bc23173c0de8b984", pattern((8, 8, 8), (8, 8, 8), opcode="0X78"), pattern(opcode="0X79")),
        form("09604643ad8f89f0062cf2df", pattern((8, 8, 8), (8, 8, 8), opcode="0X78"), pattern(opcode="0X79")),
        form("3eca9bc104bb2460c15e4586", pattern((16, 32, 32))),
        form("ebf56a9239ada55dd87525e9", pattern((16, 32, 64))),
    ]


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU assembler tools required")
class TestImmediateEvidence(unittest.TestCase):
    def test_complete_evidence(self):
        output = io.StringIO()
        with redirect_stdout(output):
            verify(catalog())
        lines = output.getvalue().splitlines()
        self.assertEqual(len(lines), 28)
        self.assertTrue(lines[0].endswith("c8341217"))
        self.assertTrue(lines[-1].endswith("48b8f0debc9a78563412"))

    def test_late_width_failure_has_no_partial_evidence(self):
        forms = catalog()
        # The final case is a 64-bit MOV; preceding modes remain valid.
        forms[-1]["patterns"][0]["explicit_immediate_reads"][0]["bits_by_operand_size"]["64"] = 17
        output = io.StringIO()
        with redirect_stdout(output), self.assertRaisesRegex(ValueError, "invalid encoded immediate width"):
            verify(forms)
        self.assertEqual(output.getvalue(), "")


if __name__ == "__main__":
    unittest.main()
