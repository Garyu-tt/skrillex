"""Run from this directory. The private pair is optional for the public checks."""
import json
import os
from pathlib import Path
import unittest

import cost

EVIDENCE = Path(os.environ.get('SKR_EVIDENCE', cost.HERE.parent))
PUBLISHED = (cost.HERE / 'cost.json').read_bytes()
REPORT = json.loads(PUBLISHED)


class Public(unittest.TestCase):
    def test_published_references(self):
        lib, bins, baseline = cost.reference(EVIDENCE)
        self.assertEqual(len(bins), 19)
        self.assertEqual(baseline['sha256'], REPORT['comparison']['g04_runner_sha256'])
        self.assertEqual(REPORT['parser_sha256'], cost.PARSER)
        self.assertTrue(all(k in REPORT['total'] for k in lib['COUNTERS']))
        self.assertEqual(cost.encode(REPORT), PUBLISHED)

    def test_stage_coverage(self):
        stages, total = REPORT['stages'], REPORT['total']
        self.assertEqual(len(stages), len(cost.CUTS))
        prev, name = 0, 'start'
        for w, (label, idx, n, digest) in zip(stages, cost.CUTS):
            self.assertEqual((w['start'], w['first_pair']), (name, prev+1))
            self.assertEqual((w['end'], w['last_pair'], w['prefix_bytes'], w['prefix_sha256']),
                             (label, idx, n, digest))
            prev, name = idx, label
        self.assertEqual(prev, REPORT['periodic_pairs'] + REPORT['final_pairs'])
        for field in ('retired', 'calls', 'elapsed_ns', 'lookups', 'misses', 'miss_pc',
                      'emit_success', 'overflow_retries', 'lift_failures'):
            self.assertEqual(sum(w[field] for w in stages), total[field])
            self.assertEqual(sum(w[field] for w in stages[-3:]), REPORT['dispatch_to_stop'][field])

    def test_accounting(self):
        for r in (REPORT['total'], REPORT['dispatch_to_stop']):
            self.assertEqual(r['lookups'], r['hit_prefix'] + r['hit_full'] + r['misses'])
            self.assertGreater(r['hit_prefix'] + r['hit_full'], r['cache_hits'])
            self.assertEqual(r['misses'], sum(v for k, v in r.items() if k.startswith('miss_')))
            self.assertEqual(r['emitter_calls'], r['emit_attempts'] + r['overflow_retries'])
            for key, value in cost.rates(r).items():
                self.assertEqual(r[key], value)
        self.assertEqual(REPORT['sync_markers'], REPORT['total']['emit_success']//10000)
        self.assertEqual(REPORT['terminal_remainder']['retired'], 4243551)
        self.assertEqual(REPORT['late_periodic']['elapsed_ns'] + REPORT['terminal_remainder']['elapsed_ns'],
                         REPORT['dispatch_to_stop']['elapsed_ns'])

    def test_nominal_windows(self):
        c = REPORT['comparison']
        self.assertFalse(c['workload_equivalence_verified'])
        self.assertEqual(len(c['nominal_windows']), 19)
        self.assertEqual(c['unequal_complete_endpoints'], 18)
        self.assertTrue(all(w['g04_end'] != w['g06_end'] for w in c['nominal_windows']))
        self.assertIsNone(c['nominal_windows'][-1]['target'])
        self.assertEqual(c['nominal_windows'][-1]['g06_end'], REPORT['total']['retired'])

    def test_reject_broken_partition_and_counter_regression(self):
        lib, _, _ = cost.reference(EVIDENCE)
        keys = lib['COUNTERS']
        zero = dict.fromkeys(keys, 0)
        valid = {k: REPORT['total'][k] for k in keys}
        self.assertEqual(cost.period([zero, valid], 0, 1, keys)['retired'], 5286739919)
        for k in ('lookups', 'miss_pc', 'overflow_retries', 'hit_full', 'miss_bytes'):
            with self.subTest(field=k), self.assertRaises(ValueError):
                cost.period([zero, {**valid, k: valid[k]+1}], 0, 1, keys)
        with self.assertRaises(ValueError):
            cost.period([{**zero, 'lift_failures': 11}, valid], 0, 1, keys)

    def test_reject_unpinned_snapshot(self):
        with self.assertRaisesRegex(ValueError, 'snapshot digest'):
            cost.inputs(b'{}', b'')


@unittest.skipUnless(os.environ.get('G06_TERMINAL'), 'private G06 terminal pair absent')
class Private(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.path = Path(os.environ['G06_TERMINAL'])
        cls.snapshot = (cls.path / 'snapshot.json').read_bytes()
        cls.data = (cls.path / 'runner.log').read_bytes()
        cost.inputs(cls.snapshot, cls.data)
        cls.lib, cls.bins, cls.base = cost.reference(EVIDENCE)
        cls.rows, cls.budget = cls.lib['parse'](cls.data)

    def test_complete_reproduction(self):
        report, periods = cost.reproduce(self.path, EVIDENCE)
        self.assertEqual(cost.sha(cost.encode(report)), cost.sha(PUBLISHED))
        self.assertEqual(len(periods), 661)
        self.assertEqual(cost.sha(cost.encode(periods)), REPORT['interval_series_sha256'])
        for i, d in enumerate(periods, 1):
            self.assertEqual((d['first_pair'], d['last_pair']), (i, i))
            self.assertEqual(set(d) - {'first_pair', 'last_pair'}, set(self.lib['COUNTERS']))
        self.assertEqual(sum(d['elapsed_ns'] for d in periods), 9106408164964)
        self.assertEqual(max(periods, key=lambda d: d['elapsed_ns'])['last_pair'], 599)
        self.assertEqual(sum(5*d['emit_success'] >= d['retired'] for d in periods[578:660]), 58)

    def test_reject_truncated_or_changed_runner(self):
        for data in (self.data[:-1], self.data + b' ', b'!' + self.data[1:]):
            with self.assertRaisesRegex(ValueError, 'runner identity'):
                cost.inputs(self.snapshot, data)

    def test_reject_changed_prefix_or_boundary(self):
        with self.assertRaisesRegex(ValueError, 'runner prefix'):
            cost.boundaries(b'!' + self.data[1:], self.rows)
        rows = list(self.rows)
        rows[579] = dict(rows[579], end=cost.CUTS[4][2])
        with self.assertRaisesRegex(ValueError, 'prefix boundary'):
            cost.boundaries(self.data, rows)

    def test_reject_missing_duplicate_or_wrong_status(self):
        for rows in (self.rows[:-1], self.rows + self.rows[-1:],
                     self.rows[:578] + [self.rows[577]] + self.rows[579:]):
            with self.assertRaises(ValueError):
                cost.validate_rows(rows, self.budget)
        for pos, k, v in ((426, 'status', 6), (660, 'final', 1), (661, 'status', 6),
                          (661, 'retired', 5286739918)):
            rows = list(self.rows)
            rows[pos] = dict(rows[pos], **{k: v})
            with self.assertRaises(ValueError):
                cost.validate_rows(rows, self.budget)
        with self.assertRaises(ValueError):
            cost.validate_rows(self.rows, dict(self.budget, max_calls=1100000))

    def test_reject_mislabelled_baseline(self):
        bins = [dict(w) for w in self.bins]
        bins[0]['cut'] = '100000001'
        with self.assertRaises(ValueError):
            cost.compare(self.lib, self.rows, bins, self.base)


if __name__ == '__main__':
    unittest.main()
