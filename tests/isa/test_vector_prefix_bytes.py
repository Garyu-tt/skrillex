# SPDX-License-Identifier: GPL-3.0-or-later
"""Mutation regression for the fixed lane fixtures (requires GNU as/objcopy)."""
import contextlib
import io
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


class LaneEncodingTest(unittest.TestCase):
    def test_operand_bits(self):
        cases = list(oracle.vectors())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assembly = ".text\n" + "".join(asm + "\n.balign 16,0\n" for asm, *_ in cases)
            subprocess.run(["as", "--64", "-o", root / "oracle.o", "-"],
                           input=assembly, text=True, check=True)
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root / "oracle.o",
                            root / "oracle.bin"], check=True)
            blob = (root / "oracle.bin").read_bytes()
        # Synthetic selector catalog: this test isolates byte validation, not XED import.
        forms = []
        for i, (_, marker, name, _, memory, _, vl, _, w) in enumerate(cases):
            pp = {"VADDPS": 0, "VADDPD": 1, "VADDSS": 2, "VADDSD": 3}.get(name, 1)
            forms.append({"id": str(i), "iclass": name, "patterns": [{
                "tokens": [marker, ("VL128", "VL256", "VL512")[vl]],
                "modrm_domains": {"MOD": [0 if memory else 3]},
                "explicit_xed_w": w, "encoded_pp": pp, "explicit_xed_vl": vl}]})
        with contextlib.redirect_stdout(io.StringIO()):
            oracle.verify(forms)
        for i, case in enumerate(cases):
            if case[-1] is None:
                continue
            for offset in (1, 2, 4):
                for bit in range(8):
                    with self.subTest(asm=case[0], offset=offset, bit=bit):
                        mutated = bytearray(blob)
                        mutated[16 * i + offset] ^= 1 << bit

                        def fake_run(args, **kwargs):
                            if args[0] == "objcopy":
                                Path(args[-1]).write_bytes(mutated)

                        with patch.object(oracle.subprocess, "run", fake_run), contextlib.redirect_stdout(io.StringIO()):
                            with self.assertRaises(ValueError):
                                oracle.verify(forms)


if __name__ == "__main__":
    unittest.main()
