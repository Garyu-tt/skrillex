# SPDX-License-Identifier: GPL-3.0-or-later
"""Boundary regressions for the offline SLEIGH candidate generator."""
import sys
import unittest
from types import SimpleNamespace as NS
from unittest.mock import patch

from tools.isa.sleigh_usir import Unsupported, compile_one


class Decoder:
    def __init__(self, length):
        self.length = length
        self.calls = []

    def reset(self):
        self.calls.append("reset")

    def disassemble(self, code, *, base_address, max_instructions):
        self.calls.append(("decode", code, base_address, max_instructions))
        return NS(instructions=[NS(length=self.length, mnem="NOP")])

    def translate(self, code, *, base_address, max_instructions):
        self.calls.append(("translate", code, base_address, max_instructions))
        return NS(ops=[NS(opcode=NS(name="IMARK"),
                          inputs=[NS(offset=base_address, size=self.length)])])


class FactoryBoundaryTests(unittest.TestCase):
    def test_invalid_decoder_lengths_never_reach_translation(self):
        for length in (-1, 0, 3):
            with self.subTest(length=length), patch.dict(sys.modules, {"pypcode": NS()}):
                ctx = Decoder(length)
                with self.assertRaisesRegex(Unsupported, "incomplete instruction"):
                    compile_one(b"\x90\xcc", context=ctx)
                self.assertEqual(ctx.calls, ["reset", ("decode", b"\x90\xcc", 0x1000, 1)])

    def test_translation_resets_context_and_receives_only_decoded_bytes(self):
        with patch.dict(sys.modules, {"pypcode": NS()}):
            ctx = Decoder(1)
            result = compile_one(b"\x90\xcc", context=ctx)
        self.assertEqual(ctx.calls, ["reset", ("decode", b"\x90\xcc", 0x1000, 1),
                                     "reset", ("translate", b"\x90", 0x1000, 1)])
        self.assertEqual(result["bytes"], "90")
        self.assertEqual(result["length"], 1)


if __name__ == "__main__":
    unittest.main()
