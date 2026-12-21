#!/usr/bin/env python3
"""Verify Native15 G07 counter intervals from completed runner prefixes only."""
import argparse
from bisect import bisect_right
from datetime import datetime, timedelta
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
PARSER = 'd2eba033bad245694cb53f588b66a58ca02943b9f601bbab17e222052b2dae21'
HELPERS = '2b58c701937cf9090e6a6a14775efca103c893537a1edc327ddc95c0a8959be1'
BASELINE = '39b69cef1b2cef1f4d2da5806f7d5ba0a5a20b8b14d1fd80cd24a70181cf8bbf'
CLOSURE = 'ecff35511e9c6026943732ce9778bb57c1efbddccf2d12a6b8ab693cf509e3df'
IDENTITY = 'b74afc5449ee0cf552bdb9e7f08544275883d7daf1a144507b00ceffa53405e3'
PROJECTION = '761d7e93a8a9777cfaeedcbb53d50c7cb7524f336f111da04732a2bfdc92cef1'
PERIODS = '6d8da07130a636c806573a4269dd5494e5e3b4cde2fd1c345b7802d4391fe95e'
# One-based observation numbers from Exoboot verify_g07_closed.py.
CUTS = dict(prompt=14, started=25, readiness=35, setup=38, manifests=42,
            dispatch=45, pending_1=47, pending_2=58, pending=62, terminal=64)


def require(ok, label):
    if not ok:
        raise ValueError(label)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def encode(value):
    return (json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + '\n').encode('ascii')


def read(path, limit, digest=None):
    require(not path.is_symlink() and path.is_file() and path.stat().st_size <= limit, 'input')
    with path.open('rb') as f:
        data = f.read(limit+1)
    require(len(data) <= limit and (digest is None or sha(data) == digest), 'file digest')
    return data


def pinned(path, digest):
    data = read(path, 100000, digest)
    module = dict(__file__=str(path), __name__='reference')
    exec(compile(data, path.name, 'exec'), module)
    return module


def locate(ends, terminal, prefix, descriptor, previous):
    n = len(prefix)
    require(previous <= n <= len(terminal) and terminal.startswith(prefix), 'runner prefix')
    require(descriptor == dict(size=n, sha256=sha(prefix)), 'runner metadata')
    return bisect_right(ends, n) - 1


def checkpoints(files, terminal, rows, summary):
    anchors = {**summary['milestone_snapshot_sha256'], 'terminal': summary['terminal_snapshot_sha256']}
    require(anchors.keys() == CUTS.keys(), 'milestones')
    ends = [r['end'] for r in rows]
    projection, cuts = [], {}
    previous, finished = 0, None
    for i, path in enumerate(files, 1):
        require(not path.parent.is_symlink(), 'snapshot directory')
        raw = read(path, 65536)
        m = json.loads(raw)
        start = datetime.fromisoformat(m['observed_utc'])
        end = datetime.fromisoformat(m['finished_utc'])
        require(start.utcoffset() == end.utcoffset() == timedelta(0) and start <= end and
                (finished is None or finished < start) and
                path.parent.name == start.strftime('proof-%Y%m%dT%H%M%S.%fZ'), 'order')
        require(m['identity_sha256'] == IDENTITY and m['snapshot_atomic'] is False
                and m['terminal_checkpoint'] is (i == 64), 'observation')
        descriptor = m['files']['runner.log']
        prefix = read(path.with_name('runner.log'), len(terminal))
        pair = locate(ends, terminal, prefix, descriptor, previous)
        projection.append([sha(raw), len(prefix), descriptor['sha256'], pair])
        previous, finished = len(prefix), end
        if i == 63:
            require(sha(raw) == summary['intermediate_stop']['snapshot_sha256'] and
                    prefix == terminal, 'intermediate stop')
        for label, obs in CUTS.items():
            if obs == i:
                require(sha(raw) == anchors[label], 'milestone')
                cuts[label] = dict(observation=i, pair=pair, prefix_bytes=len(prefix),
                                   prefix_sha256=descriptor['sha256'], snapshot_sha256=sha(raw))
    require(sha(encode(projection)) == PROJECTION, 'observation projection')
    return cuts, sum(a[-1] == b[-1] for a, b in zip(projection, projection[1:]))


def validate(rows, budget, runner, counters):
    require(budget == dict(profile='graphics-boot-budget', requested=12000000000,
                           retired_limit=12000000000, max_calls=1650000, call_limit=1650000), 'budget')
    require(len(rows) == runner['progress_samples']+2 == runner['paired_runtime_and_fixed_samples']+1
            == 730 and rows[-1]['tick'] == runner['sync_markers']*10000, 'sample counts')
    expected = {**runner['final_fixed'], **{k.replace('-', '_'): v
                for k, v in runner['final_runtime'].items()}}
    expected['results'] = expected['calls']
    require(set(expected) == set(counters) | {'status'} and
            all(rows[-1][k] == v for k, v in expected.items()), 'closure totals')
    for i, (p, q) in enumerate(zip(rows, rows[1:]), 1):
        final = i == 729
        require(q['final'] == int(final) and q['status'] == (5 if final else 6), 'status sequence')
        step = q['retired'] - p['retired']
        require((0 < step < 8000000) if final else (8000000 <= step < 8008192), 'cadence')
        require(step <= 8192*(q['calls']-p['calls']), 'call bound')


def balance(d):
    require(d['calls'] == d['results'] and d['native_blocks'] == d['emit_success'] + d['cache_hits']
            and d['misses'] == d['lift_attempts'], 'block counts')
    require(d['prefix_probes'] == d['prefix_matches']+d['prefix_changed']+d['prefix_short']
            and d['emit_attempts'] == d['emit_success']+d['emit_failures'] <= d['misses']
            and d['overflow_executions'] <= d['overflow_retries'], 'emission counts')


def conserve(table, total, counters):
    edge = 0
    for d in table:
        require(d['first_pair'] == edge + 1 <= d['last_pair'], 'interval gap or overlap')
        edge = d['last_pair']
        balance(d)
    require(edge == total['last_pair'] and all(sum(d[k] for d in table) == total[k]
            for k in counters), 'conservation')


def peaks(span, start, stop, width, brief):
    windows = [span(i, i+width) for i in range(start, stop-width+1)]
    return {k: brief(max(windows, key=lambda x: Fraction(x[k], x['retired'])))
            for k in ('elapsed_ns', 'emit_success')}


def common(g06, g07):
    before, first = g06['stages'][5:7]
    require((before['start'], before['end'], first['start'], first['end']) ==
            ('dispatch', 'before_status', 'before_status', 'pending') and
            before['last_pair']+1 == first['first_pair'], 'G06 boundaries')
    keys = ('elapsed_ns', 'retired', 'calls', 'lookups', 'misses', 'miss_pc', 'emit_success')
    def summarize(d):
        return dict(**{k: d[k] for k in keys}, first_pair=d['first_pair'], last_pair=d['last_pair'],
                    ips=round(1e9*d['retired']/d['elapsed_ns']),
                    emits_per_1000=round(1000*d['emit_success']/d['retired'], 3))
    old = dict(first_pair=before['first_pair'], last_pair=first['last_pair'],
               **{k: before[k]+first[k] for k in keys})
    return dict(g06=summarize(old), g07=summarize(g07), workload_equivalence_verified=False)


def reproduce(base, closure, evidence):
    parser = pinned(evidence/'p1-native11-g03-profile-20261220'/'runner_slices.py', PARSER)
    ref = evidence/'p1-native14-g06-profile-20261220'
    helpers = pinned(ref/'cost.py', HELPERS)
    baseline = json.loads(read(ref/'cost.json', 100000, BASELINE))
    summary = json.loads(read(closure, 100000, CLOSURE))
    files = sorted(base.glob('proof-*/snapshot.json'))
    require(len(files) == summary['observations'] == 64, 'observation count')
    require(not files[-1].parent.is_symlink(), 'terminal directory')
    desc = summary['terminal_files']['runner.log']
    data = read(files[-1].with_name('runner.log'), desc['size'], desc['sha256'])
    require(len(data) == desc['size'], 'terminal size')
    rows, budget = parser['parse'](data)
    counters = parser['COUNTERS']
    validate(rows, budget, summary['runner'], counters)
    cuts, repeats = checkpoints(files, data, rows, summary)
    def span(a, b):
        return helpers['period'](rows, a, b, counters)
    def report(d):
        return dict(**d, **helpers['rates'](d))
    periods = [span(i-1, i) for i in range(1, len(rows))]
    require(sha(encode(periods)) == PERIODS, 'interval digest')
    points = {'start': 0, **{k: v['pair'] for k, v in cuts.items()}}
    stages = [dict(start=a, end=b, **report(span(points[a], points[b])))
              for a, b in zip(points, cuts)]
    total = span(0, points['terminal'])
    for table in (periods, stages):
        conserve(table, total, counters)
    start, stop = points['dispatch'], points['terminal']
    full = periods[start:-1]
    high = [d for d in full if 5*d['emit_success'] >= d['retired']]
    brief = helpers['brief']
    def group(group):
        return dict(count=len(group), **{k: sum(d[k] for d in group)
                    for k in ('elapsed_ns', 'retired', 'emit_success')})
    result = dict(schema='native15-g07-cost-v1', closure_sha256=CLOSURE, parser_sha256=PARSER,
                  g06_helpers_sha256=HELPERS, g06_summary_sha256=BASELINE,
                  runner_sha256=sha(data), observation_projection_sha256=PROJECTION,
                  observations=len(files), adjacent_repeated_pair_cuts=repeats, cuts=cuts,
                  interval_series_sha256=PERIODS, periodic_pairs=len(periods)-1, final_pairs=1,
                  sync_markers=rows[-1]['tick']//10000, budget=budget, total=report(total),
                  stages=stages, terminal_remainder=brief(periods[-1]),
                  dispatch_to_stop=report(span(start, stop)),
                  dispatch_to_first_pending=common(baseline, span(start, points['pending_1'])),
                  late_periodic=dict(all=group(full), at_least_200_emits_per_1000=group(high),
                                     peak_per_instruction={str(w): peaks(span, start, stop-1, w, brief)
                                                           for w in (1, 8)}))
    return result, periods


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('observations', type=Path)
    cli.add_argument('closure', type=Path)
    cli.add_argument('--evidence', type=Path, default=HERE.parent)
    cli.add_argument('--periods', action='store_true', help='emit only the 729 numeric counter deltas')
    args = cli.parse_args()
    try:
        summary, series = reproduce(args.observations, args.closure, args.evidence)
        sys.stdout.buffer.write(encode(series if args.periods else summary))
    except (OSError, ValueError, KeyError, TypeError, ArithmeticError, IndexError):
        sys.exit('G07 cost verification failed')
