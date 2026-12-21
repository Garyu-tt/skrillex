#!/usr/bin/env python3
"""Verify a completed fixed-cache v2 replay and report aggregate counters only."""
import argparse
from bisect import bisect_left, bisect_right
import csv
import hashlib
import json
from pathlib import Path
import re
import sys

G03 = '7531a52643ed9bfae71f396087f4627bdf5063a4544fa7f61cb2fc3f709d499f'
MISS = 'miss_empty miss_pc miss_span miss_budget miss_system miss_bytes'.split()
RUNTIME = 'elapsed_ns retired calls results native_blocks cache_hits'.split()
FIXED = ('lookups hit_prefix hit_full misses prefix_skip_key prefix_skip_tail prefix_probes '
         'prefix_matches prefix_short prefix_changed full_fetches full_fetch_short fetch_ad_commits '
         'fetch_ad_retries lift_attempts lift_failures emit_attempts emit_success emit_failures '
         'emitter_calls overflow_retries overflow_executions').split() + MISS
COUNTERS = RUNTIME + FIXED
ZERO = dict.fromkeys(COUNTERS + ['tick', 'end', 'rip'], 0)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def fields(line):
    pairs = [part.split('=', 1) for part in line.split()[1:]]
    values = {k.replace('-', '_'): (v if k in ('mode', 'rip') else int(v)) for k, v in pairs}
    require(len(pairs) == len(values), 'duplicate statistic')
    return values


def parse(data):
    rows = [ZERO]
    tick = end = 0
    progress = runtime = stop = total = budget = None
    for line in data.splitlines(keepends=True):
        end += len(line)
        if line.startswith(b'native syncs='):
            match = re.fullmatch(rb'native syncs=(\d+) last_size=(\d+)', line.strip())
            tick += 10000
            require(match and int(match[1]) == tick and 0 < int(match[2]) <= 65536 and total is None,
                    f'sync marker sequence at {tick}')
            continue
        if not line.startswith((b'progress ', b'runtime-stats ', b'fixed-cache-stats ', b'stop=',
                                b'native replay total syncs=', b'extended-boot-budget ', b'graphics-boot-budget ')):
            continue
        line = line.decode('ascii').strip()
        if '-boot-budget ' in line:
            require(budget is None and len(rows) == 1, 'repeated or late budget')
            profile = line.split()[0]
            limits = {'extended-boot-budget': (8000000000, 1100000), 'graphics-boot-budget': (12000000000, 1650000)}
            values = fields(line)
            budget = {k: values[k] for k in ('retired_limit', 'call_limit', 'requested', 'max_calls')}
            require((budget['retired_limit'], budget['call_limit']) == limits[profile], 'profile limits')
            budget['profile'] = profile
        elif line.startswith('progress '):
            require(progress is runtime is None and stop is None, 'orphan progress')
            progress = fields(line)
        elif line.startswith('runtime-stats '):
            require(runtime is None and stop is None and not rows[-1].get('final'), 'unexpected runtime record')
            runtime = fields(line)
            require(runtime['mode'] == 'native' and runtime['clock_valid'] == 1 and
                    runtime['counter_overflow'] == runtime['accounting_fault'] == 0, 'clock or accounting')
            require(runtime['final'] in (0, 1) and (progress is None) == bool(runtime['final']), 'progress/final')
            if progress is not None:
                require(all(progress[k] == runtime[k] for k in ('retired', 'calls', 'rip')), 'progress mismatch')
        elif line.startswith('fixed-cache-stats '):
            f = fields(line)
            require(runtime and f['version'] == 2 and f['overflow'] == 0 and
                    all(f[k] == runtime[k] for k in ('retired', 'calls', 'final')), 'unpaired stats')
            s = {k: runtime[k] for k in RUNTIME + ['rip', 'status', 'final']}
            s.update({k: f[k] for k in FIXED}, tick=tick, end=end)
            for k in COUNTERS:
                require(rows[-1][k] <= s[k] < 2**64, f'counter regression {k}, sample {len(rows)}')
            require(s['calls'] == s['results'] and s['elapsed_ns'] > rows[-1]['elapsed_ns'], 'timer or calls')
            require(re.fullmatch('[a-f0-9]{16}', s['rip']), 'bad runtime instruction address')
            hits = s['hit_prefix'] + s['hit_full']
            require(s['lookups'] == hits + s['misses'] and s['cache_hits'] <= hits, 'hit balance')
            require(s['misses'] == sum(s[k] for k in MISS) == s['lift_attempts'], 'miss balance')
            require(s['prefix_probes'] == s['prefix_matches'] + s['prefix_short'] + s['prefix_changed'],
                    'prefix balance')
            require(s['emit_success'] + s['emit_failures'] == s['emit_attempts'] <= s['misses'], 'emit balance')
            require(s['emitter_calls'] == s['emit_attempts'] + s['overflow_retries'] and
                    s['overflow_executions'] <= s['overflow_retries'], 'overflow balance')
            require(s['native_blocks'] == s['cache_hits'] + s['emit_success'], 'native block balance')
            require(tick <= s['emit_success'] < tick + 10000, 'sync tick outside hosted emission count')
            rows.append(s)
            runtime = progress = None
        elif line.startswith('stop='):
            require(stop is None and rows[-1].get('final') == 1, 'missing final sample or multiple stops')
            stop = re.search(r' rip=([0-9a-f]{16}) retired=(\d+) .* calls=(\d+)\b', line)
            require(stop and stop[1] == rows[-1]['rip'] and int(stop[2]) == rows[-1]['retired']
                    and int(stop[3]) == rows[-1]['calls'], 'stop mismatch')
        else:
            require(stop and total is None, 'out of order or duplicate sync total')
            total = int(line.split('=')[1])
    require(progress is runtime is None and stop and total is not None and budget, 'incomplete run')
    last = rows[-1]
    require(last['tick'] == tick <= total < tick + 10000 and total == last['emit_success'], 'sync total')
    require(last['calls'] <= budget['max_calls'] <= budget['call_limit'] and
            last['retired'] <= budget['requested'] <= budget['retired_limit'], 'budget exceeded')
    return rows, budget


def window(start, finish, total):
    d = {k: finish[k] - start[k] for k in COUNTERS}
    def pct(a, b):
        return round(100 * a / b, 5) if b else None
    def bounds(p):
        return (0, 0) if not p['end'] else ((total, total) if p['final'] else
                                           (p['tick'], min(total, p['tick'] + 9999)))
    lo, hi = bounds(start)
    low, high = bounds(finish)
    hits = d['hit_prefix'] + d['hit_full']
    return dict(start=start['retired'], end=finish['retired'], instructions=d['retired'], calls=d['calls'],
                seconds=round(d['elapsed_ns'] / 1e9, 6), ips=round(1e9 * d['retired'] / d['elapsed_ns']),
                lookups=d['lookups'], hits=hits, misses=d['misses'], hit_pct=pct(hits, d['lookups']),
                miss_pct=pct(d['misses'], d['lookups']), pc_of_misses_pct=pct(d['miss_pc'], d['misses']),
                emits=d['emit_success'], emit_pct=pct(d['emit_success'], d['lookups']),
                emits_per_ki=round(1000 * d['emit_success'] / d['retired'], 3) if d['retired'] else None,
                retry_pct=pct(d['overflow_retries'], d['emit_attempts']), lift_failures=d['lift_failures'],
                sync_min=max(0, low - hi), sync_max=high - lo)


def edges(rows):
    retired = [s['retired'] for s in rows]
    cuts = [(0, 0)]
    for n in [*range(100000000, 1000000001, 100000000), *range(1500000000, retired[-1] + 1, 500000000)]:
        if n <= retired[-1]:
            cuts.append((n, bisect_left(retired, n)))
    if cuts[-1][1] < len(rows) - 1:
        cuts.append((None, len(rows) - 1))
    return cuts


def windows(rows, cuts):
    out = []
    for (_, a), (key, b) in zip(cuts, cuts[1:]):
        if b > a:
            out.append(dict(cut=key, sample=b, **window(rows[a], rows[b], rows[-1]['emit_success'])))
    return out


def proofs(path, data, rows):
    # Each non-atomic archive refers to an exact prefix of this same stream.
    final = json.loads(path.with_name('snapshot.json').read_text())
    offsets = [s['end'] for s in rows]
    cuts = [('start', 0)]
    previous = 0
    for meta in sorted(path.parent.parent.glob('proof-*/snapshot.json')):
        snap = json.loads(meta.read_text())
        if snap['identity'] != final['identity']:
            continue
        info = snap['files']['runner.log']
        size = info['size']
        require(previous <= size <= len(data) and hashlib.sha256(data[:size]).hexdigest() == info['sha256'],
                'snapshot order or prefix digest')
        previous = size
        cuts.append((snap['observed_utc'], bisect_right(offsets, size) - 1))
    require(previous == len(data), 'missing final proof')
    return windows(rows, cuts)


def summary(data, rows, budget):
    last = rows[-1]
    info = {'sha256': hashlib.sha256(data).hexdigest(), 'budget': budget, 'samples': len(rows) - 1,
            'status': last['status'], 'sync_total': last['emit_success'], 'sync_markers': last['tick'] // 10000,
            'hit_minus_completed_hit': last['hit_prefix'] + last['hit_full'] - last['cache_hits'],
            'final_counters': {k: last[k] for k in COUNTERS},
            'overall': window(ZERO, last, last['emit_success'])}
    boundary = next((p for p in rows if p['retired'] >= 10**9), None)
    if boundary and boundary != last:
        info['first_billion'] = window(ZERO, boundary, last['emit_success'])
        info['after_first_billion'] = window(boundary, last, last['emit_success'])
    return info


def compare(a, b):
    # Only complete nominal windows. Different times or PCs need workload evidence.
    def index(rows):
        return {s['cut']: s for s in windows(rows, edges(rows)) if s['cut'] is not None}
    x, y = index(a), index(b)
    for n in sorted(x.keys() & y.keys()):
        u, v = x[n], y[n]
        yield dict(target=n, g03_end=u['end'], candidate_end=v['end'],
                   same_end_pc=a[u['sample']]['rip'] == b[v['sample']]['rip'],
                   g03_ips=u['ips'], candidate_ips=v['ips'], g03_hit_pct=u['hit_pct'], candidate_hit_pct=v['hit_pct'],
                   g03_emits_per_ki=u['emits_per_ki'], candidate_emits_per_ki=v['emits_per_ki'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('g03', type=Path)
    parser.add_argument('--g04', type=Path, help='second complete runner.log, no workload equivalence assumed')
    parser.add_argument('--view', choices=('summary', 'bins', 'proofs', 'samples'), default='summary')
    args = parser.parse_args()
    path = args.g03
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == G03, 'wrong G03 baseline')
    rows, budget = parse(data)
    result = {'g03': summary(data, rows, budget)}
    if args.g04:
        path = args.g04
        data = path.read_bytes()
        require(hashlib.sha256(data).hexdigest() != G03, 'identical G03 input')
        source = rows
        rows, budget = parse(data)
        shared = list(compare(source, rows))
        result.update(g04=summary(data, rows, budget), boot_equivalence='unverified',
                      graphics_12b_1650000=(budget['requested'], budget['max_calls']) == (12000000000, 1650000),
                      same_final_pc=rows[-1]['rip'] == source[-1]['rip'],
                      unequal_nominal_end_pcs=sum(not w['same_end_pc'] for w in shared),
                      unequal_actual_boundaries=sum(w['g03_end'] != w['candidate_end'] for w in shared),
                      closed_nominal_windows=shared)
    if args.view == 'summary':
        print(json.dumps(result, indent=2))
        return
    if args.view == 'proofs':
        table = proofs(path, data, rows)
    else:
        cuts = edges(rows) if args.view == 'bins' else [(i, i) for i in range(len(rows))]
        table = windows(rows, cuts)
    require(table and sum(r['instructions'] for r in table) == rows[-1]['retired'] and
            sum(r['emits'] for r in table) == rows[-1]['emit_success'], 'window totals')
    writer = csv.DictWriter(sys.stdout, fieldnames=table[0], lineterminator='\n')
    writer.writeheader()
    writer.writerows(table)


if __name__ == '__main__':
    main()
