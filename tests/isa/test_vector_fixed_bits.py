# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression for fixed EVEX ADD bits, using real GNU assembler output."""
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


@unittest.skipUnless(shutil.which('as') and shutil.which('objcopy'), 'GNU assembler tools required')
class EvexFixedBitsTest(unittest.TestCase):
    def test_fixed_bits(self):
        cases = list(oracle.vectors())
        forms = []
        pp = {'VADDPS': 0, 'VADDPD': 1, 'VADDSS': 2, 'VADDSD': 3}
        for i, (_, marker, name, _, memory, _, vl, _, w) in enumerate(cases):
            forms.append({'id': str(i), 'iclass': name, 'patterns': [{
                'tokens': [marker, ('VL128', 'VL256', 'VL512')[vl]],
                'modrm_domains': {'MOD': [0 if memory else 3]},
                'explicit_xed_w': w, 'encoded_pp': pp.get(name, 1),
                'explicit_xed_vl': vl,
            }]})
        real_run = subprocess.run
        with contextlib.redirect_stdout(io.StringIO()):
            oracle.verify(forms)
        self.assertTrue(any(case[1] == 'EVV' for case in cases))
        for index, case in enumerate(cases):
            if case[1] != 'EVV':
                continue
            for offset, mask in ((1, 8), (2, 4)):
                with self.subTest(asm=case[0], offset=offset):
                    def corrupt(args, *a, **kw):
                        result = real_run(args, *a, **kw)
                        if args[0] == 'objcopy':
                            path = Path(args[-1])
                            data = bytearray(path.read_bytes())
                            data[index * 16 + offset] ^= mask
                            path.write_bytes(data)
                        return result
                    with patch.object(oracle.subprocess, 'run', corrupt), contextlib.redirect_stdout(io.StringIO()):
                        with self.assertRaisesRegex(ValueError, 'invalid EVEX fixed bits'):
                            oracle.verify(forms)


if __name__ == '__main__':
    unittest.main()
