# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the fixed-byte oracle itself with real assembly and mutated ModRM."""
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU assembler tools required")
class VectorOracleTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cases = list(oracle.vectors())
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            assembly = ".text\n" + "".join(asm + "\n.balign 16,0\n" for asm, *_ in cls.cases)
            subprocess.run(["as", "--64", "-o", root / "oracle.o", "-"], input=assembly,
                           text=True, check=True)
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root / "oracle.o",
                            root / "oracle.bin"], check=True)
            cls.blob = (root / "oracle.bin").read_bytes()
        # Synthetic catalog selectors independent of the assembled bytes; no ISA support claim.
        cls.forms = []
        for _, marker, name, packed, memory, _, vl, _, w in cls.cases:
            pp = {"VADDPS": 0, "VADDPD": 1, "VADDSS": 2, "VADDSD": 3}.get(name, 1)
            cls.forms.append({"id": name, "iclass": name, "patterns": [{
                "tokens": [marker, ("VL128", "VL256", "VL512")[vl]],
                "modrm_domains": {"MOD": [0, 1, 2] if memory else [3]},
                "explicit_xed_w": w, "encoded_pp": pp, "explicit_xed_vl": vl if packed else None,
            }]})

    def verify_blob(self, blob):
        def replay(command, **kwargs):
            if command[0] == "objcopy":
                Path(command[-1]).write_bytes(blob)
        with patch.object(oracle.subprocess, "run", side_effect=replay), contextlib.redirect_stdout(io.StringIO()):
            oracle.verify(self.forms)

    def test_actual_assembler_bytes(self):
        self.verify_blob(self.blob)

    def test_reject_wrong_fixed_modrm(self):
        for index, (asm, _, _, _, memory, prefix, _, _, _) in enumerate(self.cases):
            offset = 16 * index + {0x62: 5, 0xc4: 4, 0xc5: 3}[prefix]
            original = self.blob[offset]
            # Change each fixed field separately. Memory MOD=01 makes the next byte
            # a displacement, not the lane immediate; R/M=4 introduces a SIB byte.
            mutations = [original ^ 8, (original & ~7) | 4]
            if memory:
                mutations.append(original | 0x40)
            for changed in mutations:
                with self.subTest(asm=asm, modrm=changed):
                    blob = bytearray(self.blob)
                    blob[offset] = changed
                    with self.assertRaisesRegex(ValueError, "unexpected opcode or operand"):
                        self.verify_blob(blob)


if __name__ == "__main__":
    unittest.main()
