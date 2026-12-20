"""Public anchors and invented counters only. No observation directory is needed."""
import argparse
from copy import deepcopy
import json
from pathlib import Path
import sys
import unittest

import after as a


def fixture(refs):
    # Minimal CPU stream with a stylized presenter suffix. No actual log bytes.
    lib,parser,g6 = refs
    data = bytearray(b'graphics-boot-budget retired-limit=12000000000 call-limit=1650000 '
                     b'requested=12000000000 max-calls=1650000\n')
    cuts = []
    def mark():
        name,time,*_ = a.CUTS[len(cuts)]
        cuts.append((name,time,len(data),a.sha(data),a.sha(name.encode())))
    emit = retry = 0
    for i in range(1,8):
        final = int(i==7)
        retired = 8000000*i if not final else 48001000
        calls = 1000*i if not final else 6001
        for _ in range(0 if final else 2):
            emit += 10000
            data.extend(f'native syncs={emit} last_size=64\n'.encode())
            if emit in (30000,90000):
                mark()
        if final:
            emit += 20
        retry += 0 if final else i*100
        common = f'retired={retired} calls={calls} rip=0000000000000010'
        if not final:
            data.extend(f'progress {common}\n'.encode())
        status = 5 if final else 12 if i==2 else 6
        data.extend((f'runtime-stats final={final} mode=native elapsed-ns={i*1000000000} clock-valid=1 '
                     f'{common} results={calls} native-blocks={emit+100*i} cache-hits={100*i} '
                     f'counter-overflow=0 status={status} accounting-fault=0\n'
                     f'fixed-cache-stats version=2 final={final} retired={retired} calls={calls} ').encode())
        c = dict.fromkeys(parser['FIXED'],0)
        c.update(lookups=emit+100*i,hit_full=100*i,misses=emit,miss_pc=emit-retry,miss_empty=retry,
                 lift_attempts=emit,emit_attempts=emit,emit_success=emit,emitter_calls=emit+retry,
                 overflow_retries=retry,overflow_executions=retry)
        data.extend((' '.join(f'{k}={v}' for k,v in c.items())+' overflow=0\n').encode())
        if i==1:
            data.extend(b'native-presenter frame=1567 producer=1567 consumer=1567 resource=4 cursor=5'
                        b' readback=0 kind=resource cause=flush resource_frames=1564 cursor_frames=1 clear_frames=2\n')
        if i in (2,4,5):
            mark()
    stop = f'stop=unsupported guest instruction rip=0000000000000010 retired={retired} opcode=f calls={calls}'
    h = a.sha(bytes(15))
    fields = dict.fromkeys('close-ok contexts-created contexts-destroyed fences commands rejected backend-failures '
                           'fence-waits polls copied-from-guest copied-to-guest'.split(),0)
    fields.update({'close-ok':1,'polls':calls})
    data.extend((stop+'\nguest-code-fingerprint version=1 rip=0000000000000010 window=15 length=15 complete=1 sha256='+h+
                 '\nnative-presenter frame=1568 producer=1568 consumer=1568 resource=0 cursor=0 readback=0 kind=clear '
                 'cause=reset resource_frames=1564 cursor_frames=1 clear_frames=3\ngpu-virgl '+
                 ' '.join(f'{key}={value}' for key,value in fields.items())+
                 f'\nnative replay total syncs={emit}\n').encode())
    data = bytes(data)
    rows,_ = parser['parse'](data)
    start = g6['period'](rows,0,1,parser['COUNTERS'])
    ready = dict(through_ready=start,periods_sha256=a.sha(a.encode([start])),verified=dict(sync_markers=3))
    runner = dict(paired_runtime_and_fixed_samples=7,progress_samples=6,sync_markers=12,
                  final_fixed=c,final_runtime={k.replace('_','-'):rows[-1][k] for k in parser['RUNTIME'] if k!='results'},
                  stop_record_sha256=a.sha(stop.encode()),fingerprint_sha256=h,gpu_close=fields)
    return data,runner,ready,cuts


class TestAfter(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.refs = a.references(ARGS.evidence)
        cls.data,cls.runner,cls.ready,cls.cuts = fixture(cls.refs)

    def test_public_endpoints(self):
        report = a.main(ARGS)
        self.assertFalse(report['runner_replayed'])
        d = report['ready_to_stop']
        self.assertEqual(d['misses'],371833989)
        self.assertEqual(d['emit_success'],371821038)
        self.assertEqual(d['emitter_calls'],375243965)
        self.assertEqual(d['empty_minus_retries'],8)
        self.assertEqual(d['overflow_retries'],d['emitter_calls']-d['emit_success'])
        self.assertEqual(d['retired'],1681333777)
        self.assertEqual(report['gpu_whole_run']['resource_frames'],1564)
        self.assertEqual(report['dispatch_ready_vs_ready_stop']['delta_misses_per_1000'],2.589331)
        self.assertEqual(a.encode(report),(a.HERE/'endpoints.json').read_bytes())

    def test_published_replay(self):
        blob = (a.HERE/'after.json').read_bytes()
        self.assertEqual(a.sha(blob),'d96e8ea4714bf505e8beaf52bd8e1e86b375105cf75dfac7ddd82cae4b791647')
        report = json.loads(blob)
        self.assertEqual(a.encode(report),blob)
        self.assertTrue(report['runner_replayed'])
        self.assertEqual(report['periods_sha256'],'142613d3cab74155ce72e3645139c6082cc370e1a8c6f62f3e4c43d1157fdf03')
        for key,value in a.main(ARGS).items():
            if key != 'runner_replayed':
                self.assertEqual(report[key],value)
        stages = report['stages']
        self.assertEqual([(s['first_pair'],s['last_pair']) for s in stages],
                         [(790,792),(793,957),(958,958),(959,962),(963,1000)])
        for key in ('retired','calls','elapsed_ns','misses','miss_empty','miss_pc','emit_success',
                    'lookups','emitter_calls','overflow_retries','overflow_executions'):
            self.assertEqual(sum(r[key] for r in stages),report['ready_to_stop'][key])
            self.assertEqual(sum(r[key] for r in stages[2:]),report['authenticated_to_stop'][key])
        lo,hi = report['cuts']['authenticated']['extra_emits_in_log_bracket']
        lo2,hi2 = report['cuts']['boundary']['extra_emits_in_log_bracket']
        n = stages[2]['emit_success']
        self.assertEqual((n+lo2-hi,n+hi2-lo),(230001,249999))

    def test_discrete_edges(self):
        report = a.replay(self.data,self.runner,self.ready,self.refs,self.cuts)
        self.assertEqual([x['pairs'] for x in report['stages']],[1,2,0,1,2])
        self.assertNotIn('ips',report['stages'][2])
        self.assertEqual(report['cuts']['boundary']['pair'],4)
        self.assertEqual(report['cuts']['boundary']['extra_emits_in_log_bracket'],[10000,19999])
        self.assertEqual(report['ready_to_stop']['retired'],40001000)
        self.assertEqual(report['authenticated_to_stop']['retired'],16001000)
        self.assertEqual(report['terminal_remainder']['retired'],1000)
        self.assertEqual(report['gpu_after_ready']['teardown_reset_clears'],1)
        full = report['post_ready_complete_periods']
        self.assertEqual((full['full_periods'],full['peak']['last_pair'],full['top_retries']),(5,6,600))
        for pattern in (b'0000000000000010',b'native-presenter ',b'runtime-stats ',b'/tmp/'):
            self.assertNotIn(pattern,a.encode(report))

    def test_bad_prefixes(self):
        for index in range(len(self.cuts)):
            cuts = self.cuts[:]
            key,time,n,h,meta = cuts[index]
            cuts[index] = (key,time,n-1,h,meta)
            with self.assertRaises(ValueError):
                a.replay(self.data,self.runner,self.ready,self.refs,cuts)
        with self.assertRaises(ValueError):
            a.replay(self.data,self.runner,self.ready,self.refs,self.cuts[::-1])

    def test_bad_totals_and_identity(self):
        for key in ('through_ready','periods_sha256','verified'):
            ready = deepcopy(self.ready)
            ready[key] = dict(sync_markers=0)
            with self.assertRaises(ValueError):
                a.replay(self.data,self.runner,ready,self.refs,self.cuts)
        for key in ('stop_record_sha256','fingerprint_sha256','sync_markers','progress_samples'):
            with self.assertRaises(ValueError):
                a.replay(self.data,{**self.runner,key:('0'*64 if key.endswith('sha256') else 0)},self.ready,self.refs,self.cuts)
        for key in self.runner['final_fixed']:
            r = deepcopy(self.runner)
            r['final_fixed'][key] += 1
            with self.assertRaises(ValueError):
                a.replay(self.data,r,self.ready,self.refs,self.cuts)

    def test_malformed_stream(self):
        changes = [(b'cause=reset',b'cause=flush'),(b'kind=clear',b'kind=resource'),
                   (b'close-ok=1',b'close-ok=0'),(b'final=1',b'final=0'),(b'status=5',b'status=6'),
                   (b'syncs=120000',b'syncs=120001'),(b'lookups=120720',b'lookups=120721'),
                   (b'clock-valid=1',b'clock-valid=0'),(b'calls=6001',b'calls=6002')]
        for old,new in changes:
            self.assertIn(old,self.data)
            with self.subTest(field=old),self.assertRaises(ValueError):
                a.replay(self.data.replace(old,new,1),self.runner,self.ready,self.refs,self.cuts)
        with self.assertRaises(ValueError):
            a.replay(self.data[:-1],self.runner,self.ready,self.refs,self.cuts)


if __name__=='__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--evidence',type=Path,default=a.HERE.parent)
    cli.add_argument('closure',type=Path)
    ARGS = cli.parse_args()
    ARGS.runner = None
    unittest.main(argv=[sys.argv[0]])
