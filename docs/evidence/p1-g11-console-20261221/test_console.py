#!/usr/bin/env python3
"""Offline tests, no private samples or serial streams."""
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import runpy
import types
import unittest

D = Path(__file__).resolve().parent
c = types.SimpleNamespace(**runpy.run_path(str(D/'console.py')))


def row(i):
    rip = int(i)
    return dict({k:i*10 for k in c.m.NUMBERS}, producer=i, status=6, rip=rip)


class Console(unittest.TestCase):
    def test_map(self):
        data = (b'ffffffff81453cb0 t pfn_valid\n'
                b'ffffffff81453db0 t __pfx_perf_trace_alloc_vmap_area\n'
                b'ffffffff8226e530 t pv_native_safe_halt\n')
        c.check_map(data)
        for bad in (data+data, data.replace(b'db0',b'daf'),data.replace(b'halt',b'wait')):
            with self.assertRaises(ValueError):
                c.check_map(bad)

    def test_boundaries(self):
        rows = [row(i) for i in range(1,7)]
        for item, addr in zip(rows, (c.LOW,c.LOW-1,c.LOW,c.HIGH-1,c.HIGH,c.m.RIP)):
            item['rip'] = addr
        rows[-1]['status'] = 12
        z = c.interval(rows,1,6)
        self.assertEqual((z['samples'],z['halted'],z['pfn_valid_positions']),(5,1,2))
        self.assertEqual(z['delta']['producer'],5)
        for a,b in [(0,1),(3,3),(4,1),(2,7)]:
            with self.assertRaises(ValueError):
                c.interval(rows,a,b)
        malformed = deepcopy(rows)
        malformed[-1]['rip'] += 1
        with self.assertRaises(ValueError):
            c.interval(malformed,1,6)

    def test_group(self):
        b = (D/'summary.json').read_bytes()
        self.assertEqual(sha256(b).hexdigest(),
                         '43eb19b9c165be2fdb68b24d68f8207a46307d8fbbebd30de1cdde7698227daf')
        report = json.loads(b)
        for group in ('g10','g11'):
            x = report[group]
            pieces = [x[k] for k in ('primary_to_prompt','prompt_to_readiness',
                                      'readiness_to_manifests')]
            both = x['primary_to_manifests']
            for k in ('halted','samples','pfn_valid_positions','kernel_positions'):
                self.assertEqual(sum(r[k] for r in pieces), both[k])
            for k in both['delta']:
                self.assertEqual(sum(r['delta'][k] for r in pieces),both['delta'][k])
            self.assertEqual(x['equal_pair_window']['samples'], 12)
            for k, cut in zip(('prompt','readiness','manifests'), c.CUTS[group]):
                self.assertEqual(tuple(x['prefix'][k][n] for n in ('pairs','bytes','sha256')),cut)

    def test_frame(self):
        for i,k in enumerate(('reset','disable','scanout','flush','scanout','flush'),1):
            b = c.frame(i)
            self.assertIn(('cause='+k+' ').encode(),b)
            self.assertIn(f'producer={i} consumer={i} '.encode(),b)
        with self.assertRaises(ValueError):
            c.frame(0)

    def test_integrity(self):
        path = D/'summary.json'
        data = path.read_bytes()
        for size, digest in [(len(data)+1,sha256(data).hexdigest()),(len(data),'0'*64)]:
            with self.assertRaises(ValueError):
                c.read(path,size,digest)
        with self.assertRaises(ValueError):
            c.parse(c.VIEW+b'\n'+c.IMPORT+b'\n'+c.frame(2)+b'\n')


if __name__ == '__main__':
    unittest.main()
