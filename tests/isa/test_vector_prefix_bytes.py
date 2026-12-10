# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression controls for the independent GNU vector-byte oracle."""
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


@unittest.skipUnless(shutil.which('as') and shutil.which('objcopy'), 'GNU assembler tools required')
class VectorByteOracleTests(unittest.TestCase):
    def test_exact_operands_and_lane_immediate(self):
        cases = list(oracle.vectors())
        forms = []
        for i, (_, marker, name, packed, memory, prefix, vl, opcode, w) in enumerate(cases):
            pp = 1 if w is not None else {'VADDPS': 0, 'VADDPD': 1, 'VADDSS': 2, 'VADDSD': 3}[name]
            forms.append({'id': str(i), 'iclass': name, 'patterns': [{
                'tokens': [marker, ('VL128', 'VL256', 'VL512')[vl]],
                'modrm_domains': {'MOD': [0 if memory else 3]},
                'explicit_xed_w': w, 'encoded_pp': pp, 'explicit_xed_vl': vl}]})
        real_run = subprocess.run
        with contextlib.redirect_stdout(io.StringIO()):
            oracle.verify(forms)
        for mutation, diagnostic in [('modrm', 'ModRM register/base'),
                                     ('B', 'inverted B extension'), ('lane', 'lane immediate')]:
            for i, (asm, _, _, _, _, prefix, _, _, w) in enumerate(cases):
                if mutation == 'B' and prefix not in (0xc4, 0x62):
                    continue
                if mutation == 'lane' and w is None:
                    continue
                with self.subTest(mutation=mutation, asm=asm):
                    def run(args, *a, **kw):
                        result = real_run(args, *a, **kw)
                        if args[0] == 'objcopy':
                            p = Path(args[-1])
                            blob = bytearray(p.read_bytes())
                            oi = {0xc4: 3, 0xc5: 2, 0x62: 4}[prefix]
                            pos = 16 * i + {'modrm': oi + 1, 'B': 1, 'lane': oi + 2}[mutation]
                            blob[pos] ^= 0x20 if mutation == 'B' else 1
                            p.write_bytes(blob)
                        return result
                    with patch.object(oracle.subprocess, 'run', run), contextlib.redirect_stdout(io.StringIO()):
                        with self.assertRaisesRegex(ValueError, diagnostic):
                            oracle.verify(forms)
