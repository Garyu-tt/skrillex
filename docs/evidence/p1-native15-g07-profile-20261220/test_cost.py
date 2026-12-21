"""Public numerical checks and synthetic failures. No observation directory needed."""
import json
import unittest

import cost


class Profile(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.raw = (cost.HERE/'cost.json').read_bytes()
        cls.r = json.loads(cls.raw)
        cls.total = cls.r['total']
        cls.stages = cls.r['stages']
        exclude = {'first_pair', 'last_pair', 'ips', 'emits_per_1000', 'lookup_hit_pct',
                   'pc_of_misses_pct', 'retries_per_100_attempts'}
        cls.keys = set(cls.total) - exclude

    def test_published(self):
        self.assertEqual(self.raw, cost.encode(self.r))
        self.assertEqual(cost.sha(self.raw), '7f209a82a4dae582b9a6c6a6e069781763ab5bb3cab80ea7c5e972cc83e69383')
        self.assertEqual(self.r['interval_series_sha256'], cost.PERIODS)
        self.assertEqual(self.r['observation_projection_sha256'], cost.PROJECTION)
        self.assertEqual(len(self.keys), 34)
        self.assertEqual((self.total['retired'], self.total['calls'], self.total['emit_success']),
                         (5831241971, 723414, 1007294290))
        self.assertEqual(self.r['sync_markers'], self.total['emit_success']//10000)
        self.assertEqual([x['end'] for x in self.stages], list(cost.CUTS))
        for d in self.stages:
            self.assertEqual(self.r['cuts'][d['end']]['pair'], d['last_pair'])
            self.assertEqual(d['lookups'], d['hit_prefix'] + d['hit_full'] + d['misses'])
            self.assertEqual(d['misses'], sum(d[k] for k in self.keys if k.startswith('miss_')))
            self.assertEqual(d['emitter_calls'], d['emit_attempts'] + d['overflow_retries'])
            self.assertEqual(d['emits_per_1000'], round(1000*d['emit_success']/d['retired'], 3))
        cost.conserve(self.stages, self.total, self.keys)

    def test_late(self):
        after = self.r['dispatch_to_stop']
        complete = self.r['late_periodic']['all']
        for k in self.keys:
            self.assertEqual(sum(d[k] for d in self.stages[-4:]), after[k])
        for k in ('elapsed_ns', 'retired', 'emit_success'):
            self.assertEqual(complete[k] + self.r['terminal_remainder'][k], after[k])
        self.assertEqual(complete['count'], 152)
        self.assertEqual(after['retired'], 1220978355)
        self.assertEqual(after['hit_prefix'] + after['hit_full'] - after['cache_hits'], 5323)
        common = self.r['dispatch_to_first_pending']
        self.assertFalse(common['workload_equivalence_verified'])
        self.assertTrue(all(self.stages[-4][k] == v for k,v in common['g07'].items()))
        self.assertEqual(common['g06']['retired'], 384176902)
        high = self.r['late_periodic']['at_least_200_emits_per_1000']
        self.assertEqual(high['count'], 87)
        self.assertEqual(round(100*high['elapsed_ns']/complete['elapsed_ns'], 3), 61.782)

    def test_bad_accounting(self):
        for bad in (self.stages[:-1], self.stages + self.stages[-1:],
                    self.stages[:1] + self.stages[2:]):
            with self.assertRaises(ValueError):
                cost.conserve(bad, self.total, self.keys)
        for k in self.keys:
            bad = [dict(x) for x in self.stages]
            bad[-1][k] += 1
            with self.subTest(counter=k), self.assertRaises(ValueError):
                cost.conserve(bad, self.total, self.keys)

    def test_half_pair_repeated_pair_and_damaged_prefix(self):
        data = b'0123456789'
        def cut(p, prev=0, sha=None):
            return cost.locate([0, 3, 7], data, p,
                               dict(size=len(p), sha256=sha or cost.sha(p)), prev)
        self.assertEqual([cut(data[:n]) for n in (0, 3, 6, 7, 9)], [0, 1, 1, 2, 2])
        for p, prev, digest in [(b'021', 0, None), (b'01', 3, None), (data, 0, '0'*64)]:
            with self.assertRaises(ValueError):
                cut(p, prev, digest)

    def test_peak_excludes_tail_and_normalizes(self):
        # The third wins on total elapsed, the second on elapsed per instruction.
        steps = [(11, 8, 5), (10, 9, 4), (12, 8, 9), (999, 999, 1)]
        def span(a, b):
            ns, emits, n = map(sum, zip(*steps[a:b]))
            return dict(first_pair=a+1, elapsed_ns=ns, emit_success=emits, retired=n)
        top = cost.peaks(span, 0, 3, 1, lambda d: d['first_pair'])
        self.assertEqual(top, dict(elapsed_ns=2, emit_success=2))
        self.assertEqual(cost.peaks(span, 0, 3, 2, lambda d: d['first_pair'])['elapsed_ns'], 1)


if __name__ == '__main__':
    unittest.main()
