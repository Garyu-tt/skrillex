# SPDX-License-Identifier: GPL-3.0-or-later
"""The vector oracle must not publish partial evidence on failed verification."""
import contextlib
import copy
import io
import platform
import shutil
import unittest

import check_vector_prefix_bytes as oracle


@unittest.skipUnless(platform.machine().lower() in ('x86_64', 'amd64')
                     and shutil.which('as') and shutil.which('objcopy'),
                     'requires x86 GNU assembler and objcopy')
class VectorOracleEvidenceTests(unittest.TestCase):
    def test_publish_only_after_all_cases_pass(self):
        pp = {'VADDPS': 0, 'VADDPD': 1, 'VADDSS': 2, 'VADDSD': 3,
              'VPEXTRD': 1, 'VPEXTRQ': 1, 'VPINSRD': 1, 'VPINSRQ': 1}
        forms = {}
        cases = list(oracle.vectors())
        for _, marker, name, _, memory, _, vl, _, w in cases:
            key = (name, marker, vl, memory)
            forms[key] = {'id': str(key), 'iclass': name, 'patterns': [{
                'tokens': [marker, ('VL128', 'VL256', 'VL512')[vl]],
                'modrm_domains': {'MOD': [0 if memory else 3]},
                'explicit_xed_w': w, 'encoded_pp': pp[name], 'explicit_xed_vl': vl,
            }]}
        rows = list(forms.values())
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            oracle.verify(rows)
        self.assertEqual(len(output.getvalue().splitlines()), len(cases))
        for index in range(len(rows)):
            with self.subTest(index=index):
                damaged = copy.deepcopy(rows)
                damaged[index]['patterns'][0]['encoded_pp'] = 99
                output = io.StringIO()
                with contextlib.redirect_stdout(output), self.assertRaisesRegex(
                        ValueError, 'catalog selectors disagree'):
                    oracle.verify(damaged)
                self.assertEqual(output.getvalue(), '')


if __name__ == '__main__':
    unittest.main()
