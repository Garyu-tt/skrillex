#!/usr/bin/env python3
"""Reproduce the Native14 G06 cost profile from the sealed terminal pair."""
import argparse
from bisect import bisect_right
import csv
import hashlib
import io
import json
from pathlib import Path
import runpy
import sys

HERE = Path(__file__).resolve().parent
SNAPSHOT = '7105253cde00488317078e77bf5ebcdb3c09abba5cfefa89fff2275ec9d810b0'
RUNNER = '6c4bacda51c3ed10a9f9be07a33a81683f12d79e0a6255b71acdbe21d4f4bb31'
PARSER = 'd2eba033bad245694cb53f588b66a58ca02943b9f601bbab17e222052b2dae21'
G04_BINS = 'e5651863332227e60a9cd4df7e8565b4b24641b4f5435cc17cff0c52fa6c8c1c'
G04_SUMMARY = '0c90410d1e6dfa415d0710c4c7e0f4567695149ad66f0fe173c3331670274e99'
# Each cut uses the last complete pair in the identified runner prefix.
# A snapshot may include additional sync markers after that pair.
CUTS = (
    ('prompt', 272, 1245391, '0eb075f187455e8cf24946ba3f01279058d1a567342abb013f77514d7093cbda'),
    ('readiness', 426, 2362502, 'd4b067414794fa871e798f3938460a079fca397e86d67787126a6595adf90b40'),
    ('setup', 442, 2528975, 'c06301e32f9b5a0271770009e46be852ff29b600ec2d8e1058a9cf07e040d3a5'),
    ('manifests', 456, 2658386, '418227cf04e9f73211ac91ddbe8bbc497ba7b74c344eba2e71ead1c472e287e4'),
    ('dispatch', 578, 3551375, '1f2360ee25b21f478fbfecab7f303450617c7ed7b9f14aa9c95fb92fbae9c60a'),
    ('before_status', 613, 3840030, '56a7fe5234d84e9beddf7f6d8138fd282316a7b49c16984b1419d071d045578f'),
    ('pending', 626, 3940821, '488d93f6f036bcfacf7159223be2a022a1f4446473525dc448aadea89c4d1842'),
    ('terminal', 661, 4173931, RUNNER),
)


def require(ok, label):
    if not ok:
        raise ValueError(label)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def encode(value):
    return (json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + '\n').encode('ascii')


def inputs(snapshot, runner):
    require(sha(snapshot) == SNAPSHOT, 'snapshot digest')
    expected = json.loads(snapshot)['files']['runner.log']
    require(len(runner) == expected['size'] == 4173931 and
            sha(runner) == expected['sha256'] == RUNNER, 'runner identity')


def reference(root):
    parser = root / 'p1-native11-g03-profile-20261220' / 'runner_slices.py'
    g04 = root / 'p1-native12-g04-profile-20261220'
    bins = (g04 / 'bins.csv').read_bytes()
    summary = (g04 / 'compare.json').read_bytes()
    require(sha(bins) == G04_BINS and sha(summary) == G04_SUMMARY, 'G04 references')
    require(sha(parser.read_bytes()) == PARSER, 'parser digest')
    return (runpy.run_path(str(parser)), list(csv.DictReader(io.StringIO(bins.decode('ascii')))),
            json.loads(summary)['g04'])


def boundaries(data, rows):
    ends = [r['end'] for r in rows]
    points = {'start': 0}
    for label, sample, size, digest in CUTS:
        require(size <= len(data) and sha(data[:size]) == digest, 'runner prefix')
        require(bisect_right(ends, size) - 1 == sample, 'prefix boundary')
        points[label] = sample
    return points


def validate_rows(rows, budget):
    require(budget == dict(profile='graphics-boot-budget', retired_limit=12000000000,
                           requested=12000000000, call_limit=1650000, max_calls=1650000), 'budget')
    require(len(rows) == 662, '660 periodic pairs, terminal and origin')
    for i, row in enumerate(rows[1:], 1):
        status = 5 if i == 661 else 12 if i in (426, 429, 432, 443) else 6
        require(row['status'] == status and row['final'] == int(i == 661), 'status sequence')
        step = row['retired'] - rows[i-1]['retired']
        require((0 < step < 8000000) if i == 661 else (8000000 <= step < 8008192), 'cadence')
        require(row['calls'] > rows[i-1]['calls'], 'call advance')
    last = rows[-1]
    require((last['retired'], last['calls'], last['elapsed_ns'], last['emit_success']) ==
            (5286739919, 657313, 9106408164964, 883765686), 'terminal counters')


def period(rows, a, b, counters):
    d = {k: rows[b][k] - rows[a][k] for k in counters}
    require(all(v >= 0 for v in d.values()) and d['elapsed_ns'] and d['retired'], 'counter delta')
    hits = d['hit_prefix'] + d['hit_full']
    require(d['lookups'] == hits + d['misses'] and d['cache_hits'] <= hits, 'lookup delta')
    require(d['misses'] == sum(v for k, v in d.items() if k.startswith('miss_')), 'miss delta')
    require(d['emitter_calls'] == d['emit_attempts'] + d['overflow_retries'], 'emitter delta')
    return dict(first_pair=a+1, last_pair=b, **d)


def rates(d):
    return dict(ips=round(1e9*d['retired']/d['elapsed_ns']),
                emits_per_1000=round(1000*d['emit_success']/d['retired'], 3),
                lookup_hit_pct=round(100*(d['hit_prefix']+d['hit_full'])/d['lookups'], 5),
                pc_of_misses_pct=round(100*d['miss_pc']/d['misses'], 5),
                retries_per_100_attempts=round(100*d['overflow_retries']/d['emit_attempts'], 5))


def brief(d):
    fields = ('first_pair last_pair elapsed_ns retired calls lookups misses miss_pc '
              'emit_success overflow_retries lift_failures').split()
    return dict({k: d[k] for k in fields}, **rates(d))


def compare(lib, rows, bins, baseline):
    windows = lib['windows'](rows, lib['edges'](rows))
    require(len(bins) == len(windows) == 19, 'nominal window count')
    pairs = []
    for g04, g06 in zip(bins, windows):
        cut = int(g04['cut']) if g04['cut'] else None
        require(cut == g06['cut'], 'nominal window mismatch')
        pairs.append(dict(target=cut, g04_end=int(g04['end']), g06_end=g06['end'],
                          g04_ips=int(g04['ips']), g06_ips=g06['ips'],
                          g04_emits_per_1000=float(g04['emits_per_ki']),
                          g06_emits_per_1000=g06['emits_per_ki']))
    for key, name in [('instructions', 'retired'), ('emits', 'emit_success'),
                      ('lookups', 'lookups'), ('misses', 'misses'), ('calls', 'calls')]:
        require(sum(int(b[key]) for b in bins) == baseline['final_counters'][name], 'G04 totals')
        require(sum(b[key] for b in windows) == rows[-1][name], 'G06 totals')
    return dict(g04_runner_sha256=baseline['sha256'], workload_equivalence_verified=False,
                unequal_complete_endpoints=sum(w['g04_end'] != w['g06_end'] for w in pairs[:-1]),
                nominal_windows=pairs)


def analyze(data, lib, bins, baseline):
    rows, budget = lib['parse'](data)
    validate_rows(rows, budget)
    points = boundaries(data, rows)
    counters = lib['COUNTERS']

    def span(a, b):
        return period(rows, a, b, counters)

    periods = [span(i-1, i) for i in range(1, len(rows))]
    stages = []
    for (a, i), (b, j) in zip(points.items(), list(points.items())[1:]):
        stages.append(dict(start=a, end=b, **span(i, j)))
    total = span(0, points['terminal'])
    for table in (periods, stages):
        for key in counters:
            require(sum(w[key] for w in table) == total[key], 'interval conservation')
    early = next(i for i, r in enumerate(rows) if r['retired'] >= 10**9)
    dispatch = points['dispatch']
    late = span(dispatch, points['terminal'])
    complete = periods[dispatch:-1]
    high = [p for p in complete if 5*p['emit_success'] >= p['retired']]
    report = dict(
        schema='native14-g06-cost-v1', snapshot_sha256=SNAPSHOT, runner_sha256=RUNNER,
        parser_sha256=PARSER, g04_bins_sha256=G04_BINS, g04_summary_sha256=G04_SUMMARY,
        interval_series_sha256=sha(encode(periods)), periodic_pairs=len(periods)-1,
        final_pairs=1, sync_markers=rows[-1]['tick']//10000,
        total=dict(**total, **rates(total)), stages=[dict(start=w['start'], end=w['end'],
                   prefix_bytes=cut[2], prefix_sha256=cut[3], **brief(w)) for w, cut in zip(stages, CUTS)],
        first_billion=brief(span(0, early)), after_first_billion=brief(span(early, len(rows)-1)),
        dispatch_to_stop=dict(**late, **rates(late)), terminal_remainder=brief(periods[-1]),
        late_periodic=dict(count=len(complete), elapsed_ns=sum(p['elapsed_ns'] for p in complete),
                           at_least_200_emits_per_1000=len(high),
                           high_elapsed_ns=sum(p['elapsed_ns'] for p in high),
                           longest=brief(max(complete, key=lambda p: p['elapsed_ns']))),
        comparison=compare(lib, rows, bins, baseline))
    return report, periods


def reproduce(directory, evidence):
    snapshot = (directory / 'snapshot.json').read_bytes()
    data = (directory / 'runner.log').read_bytes()
    inputs(snapshot, data)
    return analyze(data, *reference(evidence))


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('terminal', type=Path)
    cli.add_argument('--evidence', type=Path, default=HERE.parent)
    cli.add_argument('--periods', action='store_true', help='emit only the 661 counter deltas')
    args = cli.parse_args()
    try:
        summary, series = reproduce(args.terminal, args.evidence)
        sys.stdout.buffer.write(encode(series if args.periods else summary))
    except (OSError, ValueError, KeyError, TypeError, ArithmeticError, IndexError):
        sys.exit('G06 cost verification failed')
