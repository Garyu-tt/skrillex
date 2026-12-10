# SPDX-License-Identifier: GPL-3.0-or-later
"""Mutate actual GNU as EVEX ADD operand fields, independent of catalog selectors."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


class EvexOperandTests(unittest.TestCase):
    def test_operand_fields(self):
        cases = list(oracle.vectors())
        pp = {"VADDPS": 0, "VADDPD": 1, "VADDSS": 2, "VADDSD": 3,
              "VPEXTRD": 1, "VPEXTRQ": 1, "VPINSRD": 1, "VPINSRQ": 1}
        forms = []
        for index, (_, marker, name, _, memory, _, vl, _, w) in enumerate(cases):
            forms.append({"id": str(index), "iclass": name, "patterns": [{
                "tokens": [marker, ("VL128", "VL256", "VL512")[vl]],
                "modrm_domains": {"MOD": [0 if memory else 3]},
                "explicit_xed_w": w, "encoded_pp": pp[name], "explicit_xed_vl": vl}]})
        # The catalog is synthetic; operand bytes come from the real assembler.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assembly = ".text\n" + "".join(asm + "\n.balign 16,0\n" for asm, *_ in cases)
            subprocess.run(["as", "--64", "-o", root / "o", "-"], input=assembly,
                           text=True, check=True)
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root / "o",
                            root / "b"], check=True)
            blob = (root / "b").read_bytes()
        self.assertEqual(len(blob), 16 * len(cases))
        with patch.object(subprocess, "run"), patch.object(Path, "read_bytes", return_value=blob), redirect_stdout(io.StringIO()):
            oracle.verify(forms)
        fields = ([(1, bit) for bit in (16, 32, 64, 128)] +
                  [(2, bit) for bit in (8, 16, 32, 64)] + [(3, 8)] +
                  [(5, bit) for bit in (1, 2, 4, 8, 16, 32)])
        count = 0
        for index, (asm, marker, *_) in enumerate(cases):
            if marker != "EVV":
                continue
            for offset, bit in fields:
                count += 1
                changed = bytearray(blob)
                changed[16 * index + offset] ^= bit
                with self.subTest(asm=asm, offset=offset, bit=bit):
                    with patch.object(subprocess, "run"), patch.object(Path, "read_bytes", return_value=bytes(changed)), redirect_stdout(io.StringIO()):
                        with self.assertRaisesRegex(ValueError, "unexpected EVEX (register selectors|ModRM)"):
                            oracle.verify(forms)
        self.assertEqual(count, 240)


if __name__ == "__main__":
    unittest.main()
