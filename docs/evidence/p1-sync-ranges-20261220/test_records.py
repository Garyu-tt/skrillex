# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic report validation without the compiler or QEMU."""
import json
from pathlib import Path
import unittest
import check


class Records(unittest.TestCase):
    def test_numeric(self):
        data = json.loads((Path(__file__).parent/'result.json').read_bytes())
        self.assertEqual(data['patch_sha256'], check.PATCH)
        for group, geometry in zip(data['runs'], [(64,64),(32,128)],strict=True):
            for case in ('mixed','small','wide'):
                actual = group[case]
                for k,v in check.oracle(case,*geometry).items():
                    self.assertEqual(actual[k],v)
                for side in ('d','i'):
                    self.assertEqual(actual[side+'_lines']-actual['distinct_'+side],actual[side+'_revisits'])
                self.assertEqual(actual['bytes']-actual['pe_bytes'],actual['fresh_bytes'])

    def test_bad_rows(self):
        line = 'sync-ranges' + ''.join(' %s=%s'%item for item in check.oracle('mixed',64,64).items())
        def check_one(record):
            check.evaluate('mixed','fresh=11 hits=128 mismatches=3 refused=8\n',
                           record+'\nnative replay total syncs=14\n',(64,64))
        check_one(line)
        for bad in [line+' calls=14', line.replace('pe_calls=3','pe_calls=2'),
                    line.replace('bytes=82732','bytes=82731'),line.replace('dline=64','dline=32'),
                    line.replace('invalid=0','invalid=1'),line.replace('saturated=0','saturated=1'),
                    line.replace('version=1','version=2'),line.replace('calls=14','calls=014')]:
            with self.assertRaises(ValueError):
                check_one(bad)

    def test_lost_marker(self):
        out = 'fresh=10000 hits=0 mismatches=0 refused=0\n'
        for stream in ['', 'native syncs=10000 last_size=60\n','native syncs=9999 last_size=64\n']:
            with self.assertRaises(ValueError):
                check.evaluate('small',out,stream+'native replay total syncs=10000\n',None)


if __name__ == '__main__':
    unittest.main()
