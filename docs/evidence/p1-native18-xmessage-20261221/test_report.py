# SPDX-License-Identifier: GPL-3.0-or-later
"""Local report checks. No process or display is created."""
import copy
import hashlib
import json
from pathlib import Path
import unittest

from compare import compare

ROOT = Path(__file__).resolve().parent


class Report(unittest.TestCase):
    def setUp(self):
        self.base = json.loads((ROOT / "result.json").read_bytes())
        self.actual = copy.deepcopy(self.base)

    def test_digest_table(self):
        deps = {name: h for h, name in (line.split() for line in
                (ROOT / 'client.sha256').read_text().splitlines())}
        self.assertEqual(len(deps),16)
        self.assertEqual(deps, self.base['libraries'])
        self.assertEqual(deps['libXaw.so.7'],
                         '18e0e839eb69d2abe4f025c288582f88e6cc8264efd3d66a9cd51e8350833ac9')

    def test_same_target_different_startup(self):
        self.actual.update(blocks=14644, entries=2647806, translated_instruction_positions=70852)
        compare(self.base,self.actual)

    def test_each_required_field(self):
        for k in self.base:
            with self.subTest(field=k), self.assertRaises(ValueError):
                compare(self.base, {n:v for n,v in self.actual.items() if n != k})

    def test_invalid_claims(self):
        for k,v in (('physical_execution',True), ('guest_pixels_captured',True),
                    ('baseline_unsupported_blocks',0),('candidate_unsupported_blocks',1),
                    ('first_block_entries',2), ('loop_back_entries',0),('following_block_entries',0),
                    ('window_sha256','0'*64), ('xaw_verified_blocks',0),
                    ('entries',1), ('blocks',False), ('labeled_vdso_entries',-1)):
            with self.subTest(field=k), self.assertRaises(ValueError):
                compare(self.base,dict(self.actual,**{k:v}))

    def test_changed_window(self):
        self.actual['windows'][1]['windows'][0][2] = 519
        with self.assertRaises(ValueError):
            compare(self.base,self.actual)

    def test_changed_library(self):
        self.actual['libraries']['libXaw.so.7'] = hashlib.sha256(b'other').hexdigest()
        with self.assertRaises(ValueError):
            compare(self.base,self.actual)


if __name__ == '__main__':
    unittest.main()
