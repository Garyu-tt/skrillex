# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import io
from pathlib import Path
import shutil
import subprocess
import unittest
from unittest.mock import patch

import check_vector_prefix_bytes as oracle


@unittest.skipUnless(shutil.which('as') and shutil.which('objcopy'), 'GNU assembler tools required')
class AddPrefixTests(unittest.TestCase):
    def test_add_pp_is_independent_of_catalog(self):
        expected = {'VADDPS': 0, 'VADDPD': 1, 'VADDSS': 2, 'VADDSD': 3}
        original_run = subprocess.run
        for case in oracle.vectors():
            asm, marker, name, packed, memory, prefix, vl, _, w = case
            if w is not None:
                continue
            for pp in range(4):
                with self.subTest(asm=asm, pp=pp):
                    # One genuine assembler case; change only physical pp, and
                    # make the synthetic catalog agree with that same change.
                    def run(args, *a, **kw):
                        result = original_run(args, *a, **kw)
                        if args[0] == 'objcopy':
                            path = Path(args[-1])
                            data = bytearray(path.read_bytes())
                            i = 1 if prefix == 0xc5 else 2
                            self.assertEqual(data[i] & 3, expected[name])
                            data[i] = (data[i] & ~3) | pp
                            path.write_bytes(data)
                        return result

                    tokens = [marker, ('VL128', 'VL256', 'VL512')[vl]]
                    forms = [{'id': 'synthetic', 'iclass': name, 'patterns': [{
                        'tokens': tokens, 'modrm_domains': {'MOD': [0, 1, 2] if memory else [3]},
                        'explicit_xed_w': None, 'encoded_pp': pp, 'explicit_xed_vl': vl}]}]
                    with patch.object(oracle, 'vectors', return_value=[case]), \
                         patch.object(oracle.subprocess, 'run', side_effect=run), \
                         contextlib.redirect_stdout(io.StringIO()):
                        if pp == expected[name]:
                            oracle.verify(forms)
                        else:
                            with self.assertRaisesRegex(ValueError, 'expected ADD pp'):
                                oracle.verify(forms)


if __name__ == '__main__':
    unittest.main()
