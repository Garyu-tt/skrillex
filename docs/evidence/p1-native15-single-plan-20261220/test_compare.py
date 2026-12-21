# SPDX-License-Identifier: GPL-3.0-or-later
"""Public summary and private input rejection tests."""
import json
import os
from pathlib import Path
import re
import unittest

import compare as c

HERE = Path(__file__).resolve().parent
LIMIT = c.LIMIT


class Summary(unittest.TestCase):
    def test_partition(self):
        r = json.loads((HERE/'result.json').read_bytes())
        self.assertEqual(r['normalized_sha256'], c.KERNEL_LOG)
        self.assertIs(r['physical_speedup_measured'], False)
        self.assertEqual(r['saved_preflights'], 32)
        a,b,d = (r['controls'][k] for k in ('reference','counter','plan'))
        self.assertEqual(len({x['raw_sha256'] for x in (a,b,d)}), 3)
        for x in (a,b,d):
            self.assertEqual([x[k] for k in ('runtime_rows','retired','calls','native_blocks','hits',
                            'synchronizations','overflow_executions')], [64,LIMIT,8194,27709611,27581834,127777,32])
            self.assertEqual(x['emitter_calls'], x['synchronizations'] + x['retries'])
        self.assertEqual([x['retries'] for x in (a,b,d)], [32,32,0])
        self.assertEqual(b['preflights']-d['preflights'], r['saved_preflights'])
        self.assertEqual(b['usir_instructions']-d['usir_instructions'], r['saved_usir_instructions'])
        for key in ('bytes','large_bytes','sequence_sha256'):
            self.assertEqual(b[key],d[key])
        self.assertRegex(b['sequence_sha256'], r'^[0-9a-f]{64}$')

    def test_bad_rows(self):
        for line in ('row x=01','row xx=2','row x=+1','row x=1 x=1','row x=-1','row x=1x'):
            with self.assertRaises(ValueError):
                c.extract(line,'x')
        for raw in (b'', b'abc\n',b'plan-check x=1\n',b'runtime-stats elapsed-ns=0\n',
                    b'fixed-cache-stats version=2 \n',b'stop=guest instruction budget exhausted\r\n'):
            with self.assertRaises(ValueError):
                c.canonical(raw,'plan',LIMIT)


@unittest.skipUnless(os.getenv('PLAN_CONTROLS'), 'private Linux logs required')
class Recordings(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root=Path(os.environ['PLAN_CONTROLS'])
        cls.logs={k:(cls.root/(k+'-'+str(LIMIT))/'runner.log').read_bytes() for k in ('reference','counter','plan')}

    def test_full_capture(self):
        verdict=c.collect(self.root,LIMIT)
        self.assertEqual(verdict,json.loads((HERE/'result.json').read_text()))

    def test_corruption(self):
        variants = [
            (b'elapsed-ns=[0-9]+', b'elapsed-ns=0'),
            (b'accounting-fault=0', b'accounting-fault=1'),
            (b'emit_failures=0', b'emit_failures=1'),
            (b'preflights=[0-9]+', b'preflights=0'),
            (b'large_bytes=[0-9]+', b'large_bytes=1'),
            (b'large=32 ', b'large=31 '),
            (b'digest=[a-f0-9]+', b'digest='+64*b'b'),
            (b'overflow_retries=0',b'overflow_retries=1'),
            (b'plan-cache-probe version=1',b'fixed-cache-stats version=2'),
            (b'rip=ffffffff8140bfe5',b'rip=ffffffff8140bfe4'),
            (b'native replay total syncs=127777',b'native replay total syncs=127778'),
            (b'guest instruction budget exhausted',b'unknown termination'),
            (b'guest-gpr rax=',b'guest-gpr rbx='),
        ]
        for pattern,replacement in variants:
            with self.subTest(pattern=pattern):
                before=self.logs['plan']
                after=re.sub(pattern,replacement,before,count=1)
                self.assertNotEqual(before,after)
                with self.assertRaises(ValueError):
                    c.compare({**self.logs,'plan':after},LIMIT)
        for extra in (b'unknown\n', b'\n'):
            with self.assertRaises(ValueError):
                c.compare({k:v+extra for k,v in self.logs.items()},LIMIT)
        for key in ('reference','counter'):
            with self.assertRaises(ValueError):
                c.compare({**self.logs,'plan':self.logs[key]},LIMIT)

    def test_shared_change(self):
        logs={k:v.replace(b'guest-gpr rax=',b'guest-gpr rbx=') for k,v in self.logs.items()}
        with self.assertRaisesRegex(ValueError,'pinned reference'):
            c.compare(logs,LIMIT)
