"""Synthetic nonterminal stream. Read only the pinned public helper sources."""
import argparse
from copy import deepcopy
import json
import os
from pathlib import Path
import sys
import unittest

import ready


def synthetic(cache_fields):
    data = ready.BUDGET+b'\n'
    meta, specs = [], []
    total = retry = 0
    for i in range(1,14):
        emit = 10000 if i%2 else 30000
        for n in range(total+10000,total+emit+1,10000):
            data += f'native syncs={n} last_size=64\n'.encode()
        total += emit
        retry += 4000 if i%2 else 0
        retired,calls = 8000000*i,1000*i
        common = f'retired={retired} calls={calls} rip=0000000000000010'
        data += (f'progress {common}\n'
                 f'runtime-stats final=0 mode=native elapsed-ns={1000000000*i} clock-valid=1 '
                 f'{common} results={calls} native-blocks={total+i*100} cache-hits={i*100} '
                 f'counter-overflow=0 status={12 if i==4 else 6} accounting-fault=0\n'
                 f'fixed-cache-stats version=2 final=0 retired={retired} calls={calls} ').encode()
        c = dict.fromkeys(cache_fields,0)
        c.update(lookups=total+100*i,hit_full=100*i,misses=total,miss_pc=total,
                 lift_attempts=total,emit_attempts=total,emit_success=total,full_fetches=total+100*i,
                 emitter_calls=total+retry,overflow_retries=retry,overflow_executions=retry)
        data += (' '.join(f'{k}={v}' for k,v in c.items())+' overflow=0\n').encode()
        if i%2:
            snapshot = dict(observed_utc=f'2026-12-20T00:00:{i:02}Z',
                finished_utc=f'2026-12-20T00:00:{i:02}.123456+00:00', identity_sha256=ready.sha(b'run'),
                terminal_checkpoint=False, snapshot_atomic=False,
                terminal_records=dict(raw_status=None,end_utc=None,both_observed=False),
                files={'runner.log':dict(size=len(data),sha256=ready.sha(data))})
            meta.append(ready.encode(snapshot))
            specs.append((ready.CUTS[i//2][0],i,retired,calls,ready.sha(meta[-1])))
    return data,meta,specs,dict(ready=(len(data),ready.sha(data)))


class TestReady(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.refs = ready.references(Path(os.environ['G08_TIMELINE']),
                                    Path(os.environ.get('SKR_EVIDENCE',ready.HERE.parent)))
        cls.data,cls.meta,cls.specs,cls.pins = synthetic(cls.refs[0]['CACHE'])
        cls.cuts = ready.anchors(cls.data,cls.meta,cls.specs,cls.pins)

    def test_population_and_totals(self):
        report,p = ready.analyze(self.data,self.cuts,self.refs)
        span = report['dispatch_to_ready']
        self.assertEqual(len(p),13)
        self.assertEqual(report['final_pairs'],0)
        self.assertEqual(report['verified']['hlt_samples'],1)
        self.assertEqual(report['verified']['sync_markers'],25)
        self.assertEqual([x['periods'] for x in report['intervals']],[2]*6)
        self.assertEqual(span['retired'],96000000)
        self.assertEqual(span['elapsed_ns'],12000000000)
        self.assertEqual(span['emits_per_1000'],2.5)
        self.assertEqual(span['emitter_calls_per_1000'],2.75)
        self.assertEqual(span['per_period_per_1000']['emit_success'],
            dict(min=1.25,max=3.75,mean=2.5,population_sd=1.25))
        self.assertEqual(span['per_period_per_1000']['emitter_calls']['population_sd'],1.0)
        self.assertEqual(len(report['matching_labels_only']),3)
        self.assertFalse(report['workload_equivalence_verified'])
        self.assertNotIn(b'0000000000000010',ready.encode([report,p]))

    def test_cuts(self):
        for bad in (self.data+b'\n',self.data[:-1],self.data.replace(b'last_size=64',b'last_size=68',1)):
            with self.assertRaises(ValueError):
                ready.anchors(bad,self.meta,self.specs,self.pins)
        with self.assertRaises(ValueError):
            ready.anchors(self.data,self.meta[::-1],self.specs,self.pins)
        with self.assertRaises(ValueError):
            ready.anchors(self.data,self.meta,self.specs,dict(self.pins,dispatch=self.pins['ready']))
        for key in ('retired','calls','pair'):
            cuts = deepcopy(self.cuts)
            cuts['pending_1'][key] += 1
            with self.assertRaises(ValueError):
                ready.series(self.data,cuts,self.refs[0])

    def test_bad_metadata_even_if_resealed(self):
        for change in ('sha','size','order','owner','terminal','records','duplicate'):
            meta,specs = self.meta[:],self.specs[:]
            m = json.loads(meta[2])
            f = m['files']['runner.log']
            if change=='sha': f['sha256'] = ready.sha(b'wrong')
            if change=='size': f['size'] -= 1
            if change=='order': m['observed_utc']='2026-12-20T00:00:01Z'
            if change=='owner': m['identity_sha256']=ready.sha(b'other')
            if change=='terminal': m['terminal_checkpoint']=True
            if change=='records': m['terminal_records']['raw_status']=0
            meta[2] = ready.encode(m)
            if change=='duplicate': meta[2] = b'{"files":{},'+meta[2][1:]
            specs[2] = (*specs[2][:-1],ready.sha(meta[2]))
            with self.subTest(change=change), self.assertRaises(ValueError):
                ready.anchors(self.data,meta,specs,self.pins)

    def test_sequence_and_extra_guards(self):
        mutations = [(b'final=0',b'final=1'), (b'version=2 final=0',b'version=2 final=1'),
                     (b'clock-valid=1',b'clock-valid=0'), (b'status=6',b'status=5'),
                     (b'lookups=10100',b'lookups=10101'),(b'calls=1000',b'calls=1001'),
                     (b'native-blocks=10100',b'native-blocks=10101'),
                     (b'last_size=64',b'last_size=65'), (b'syncs=10000',b'syncs=20000'),
                     (b'requested=12000000000',b'requested=12000000001')]
        bad_data = [self.data[:-1], self.data+b'stop=3\n', self.data+b'native replay total syncs=250000\n']
        for old,new in mutations:
            self.assertIn(old,self.data)
            bad_data.append(self.data.replace(old,new,1))
        for i,bad in enumerate(bad_data):
            with self.subTest(mutation=i), self.assertRaises(ValueError):
                ready.analyze(bad,self.cuts,self.refs)

    def test_extra_marker_does_not_move_cut(self):
        cuts = deepcopy(self.cuts)
        n = cuts['dispatch']['runner_bytes']
        cuts['dispatch']['runner_bytes'] = self.data.index(b'\n',n)+1
        self.assertEqual(ready.analyze(self.data,cuts,self.refs)[0]['dispatch_to_ready']['first_pair'],2)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--timeline',required=True)
    cli.add_argument('--evidence',default=str(ready.HERE.parent))
    args = cli.parse_args()
    os.environ.update(G08_TIMELINE=args.timeline,SKR_EVIDENCE=args.evidence)
    unittest.main(argv=[sys.argv[0]])
