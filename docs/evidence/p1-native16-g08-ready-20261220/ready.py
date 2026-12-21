#!/usr/bin/env python3
"""Measure a sealed, nonterminal G08 prefix. No guest log or host access."""
import argparse
import ast
from bisect import bisect_right
from datetime import datetime, timedelta
import hashlib
import json
from pathlib import Path
import re
import statistics
import sys

HERE = Path(__file__).resolve().parent
TIMELINE = '964040eaf10c3ffcfdc2ba074647a3cfec4bc610c4cad2f65708421a335272c6'
G06 = '2b58c701937cf9090e6a6a14775efca103c893537a1edc327ddc95c0a8959be1'
G07 = 'fcbf00e508aae997c3f85e2495cce0359b1b6dfb85c5e42dfa21062ea105590c'
BASE = '7f209a82a4dae582b9a6c6a6e069781763ab5bb3cab80ea7c5e972cc83e69383'
BUDGET = (b'graphics-boot-budget retired-limit=12000000000 call-limit=1650000 '
          b'requested=12000000000 max-calls=1650000')
# Complete pairs, retired instructions, calls and metadata hashes from
# Exoboot G08-DISPATCH-1654, G08-STATUS-1720, G08-AIGLX-1739, G08-READY-1752.
CUTS = (
    ('dispatch',576,4610224234,571006,'b22932aa0b7b2038660e32336cd697f0854c96dd67827081e5fff048727f672d'),
    ('pending_1',625,5002438906,619646,'11e681e1cd84d0c696a7e621c81059fd88fbc93e7fbf2faed96ac01a713d4a11'),
    ('pending_2',672,5378611282,667282,'669f6312179849a67c7612d561e96b248b3eeec1a8a91a7c40efd54fdf1f541d'),
    ('pending_3',714,5714790694,708769,'e22c04a28c8eae596aa2db200587dc06a5bf09256125cebeb5725342332c5ec9'),
    ('pending_4',745,5962901147,739275,'d0173e67b65cd056c473cf87a3ac15dd1f6a5beff707ce38d1aa61abd537f029'),
    ('pending_5',771,6171014299,764724,'1d275158e4174c8d04f1e0210cfb5dd960c226a025a250a5e23a9f9830348782'),
    ('ready',789,6315084337,783976,'f7d15a0cbb0963a37dd5e5aef5baf8b7e567a7a368330b74dc31a9a5dc67aa4c'),
)
RUNNER = {
    'dispatch': (3538826,'322f25c922771425e64aa2b7fefa9724709fea684feae43b74aeda22d93d2288'),
    'pending_4': (4789512,'6571e7d5e203e58da3e9a8e7cc4acdfb89658d3442a782d24bc51dd3d87f7f39'),
    'ready': (5149483,'76a7025bf5d40843078a53e203d04c4844655eee6af79626c5cad15425022f60'),
}
RUNTIME = 'elapsed_ns retired calls results native_blocks cache_hits'.split()


def need(ok, what):
    if not ok:
        raise ValueError(what)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def encode(obj):
    return (json.dumps(obj, sort_keys=True, indent=2, allow_nan=False)+'\n').encode('ascii')


def read(path, limit, digest):
    need(path.is_file() and not path.is_symlink() and 0 < path.stat().st_size <= limit, 'input size')
    with path.open('rb') as f:
        data = f.read(limit+1)
    need(len(data) <= limit and sha(data) == digest, 'input digest')
    return data


def references(timeline, evidence):
    # The complete verifier needs private owner bindings. Use only its public,
    # pure sequence functions verbatim, without importing or modifying a reader.
    tree = ast.parse(read(timeline,65536,TIMELINE))
    tree.body = [n for n in tree.body if
                 (isinstance(n,ast.Assign) and isinstance(n.targets[0],ast.Name)
                  and n.targets[0].id in ('CACHE','RUNTIME')) or
                 (isinstance(n,ast.FunctionDef) and n.name in ('pairs','sequence'))]
    need(len(tree.body)==4, 'public timeline declarations')
    t = dict(re=re, check=need)
    exec(compile(tree,'g08_timeline_02.py','exec'), t)
    def pinned(folder, digest):
        path = evidence/folder/'cost.py'
        lib = dict(__file__=str(path), __name__='reference')
        exec(compile(read(path,65536,digest),'cost.py','exec'),lib)
        return lib
    g6 = pinned('p1-native14-g06-profile-20261220',G06)
    folder = 'p1-native15-g07-profile-20261220'
    g7 = pinned(folder,G07)
    baseline = json.loads(read(evidence/folder/'cost.json',65536,BASE))
    return t,g6,g7,baseline


def unique(pairs):
    need(len(dict(pairs)) == len(pairs), 'duplicate metadata key')
    return dict(pairs)


def anchors(data, metadata, specs, pins):
    need(len(metadata) == len(specs) == 7, 'cut count')
    need((len(data),sha(data)) == pins['ready'], 'READY bytes')
    prior, end, identity = 0, None, None
    cuts = {}
    for raw,(label,pair,retired,calls,pin) in zip(metadata,specs):
        need(sha(raw) == pin, 'milestone hash')
        m = json.loads(raw, object_pairs_hook=unique)
        start = datetime.fromisoformat(m['observed_utc'].replace('Z','+00:00'))
        finish = datetime.fromisoformat(m['finished_utc'].replace('Z','+00:00'))
        need(start.utcoffset() == finish.utcoffset() == timedelta(0) and start <= finish
             and (end is None or end < start), 'snapshot order')
        need(m['terminal_checkpoint'] is False and m['snapshot_atomic'] is False
             and m['terminal_records'] == dict(raw_status=None,end_utc=None,both_observed=False)
             and m['terminal_records']['both_observed'] is False, 'nonterminal metadata')
        key = m['identity_sha256']
        need(re.fullmatch('[a-f0-9]{64}',key) and identity in (None,key), 'run identity')
        f = m['files']['runner.log']
        n = f['size']
        need(type(n) is int and prior < n <= len(data) and data[n-1] == 10, 'nested length')
        digest = sha(memoryview(data)[:n])
        need(f == dict(size=n,sha256=digest) and (label not in pins or pins[label] == (n,digest)),
             'nested digest')
        cuts[label] = dict(pair=pair,retired=retired,calls=calls,snapshot_sha256=pin,
                           runner_bytes=n,runner_sha256=digest)
        prior,end,identity = n,finish,key
    need(prior == len(data), 'unconsumed runner bytes')
    return cuts


def series(data, cuts, t):
    # sequence checks every complete progress/runtime/fixed triple through READY.
    check = t['sequence'](data,cuts['ready']['pair'])
    counters = RUNTIME + t['CACHE']
    rows = [dict.fromkeys(counters+['end'],0)]
    tick = end = budgets = 0
    for line in data[:-1].split(b'\n'):
        end += len(line)+1
        need(not line.startswith((b'stop=',b'guest-code-fingerprint ',b'fault-',b'native replay total',
             b'native-presenter close',b'native-presenter error',b'native-presenter capture=failed'))
             and b' final=1' not in line, 'terminal evidence')
        if line.startswith((b'graphics-boot-budget ',b'extended-boot-budget ')):
            need(line == BUDGET and len(rows)==1, 'profile')
            budgets += 1
        elif line.startswith(b'native syncs='):
            tick += 10000
            m = re.fullmatch(rb'native syncs=([1-9]\d*) last_size=([1-9]\d*)',line)
            need(m and int(m[1]) == tick and int(m[2]) <= 65536 and int(m[2])%4 == 0, 'sync cadence')
        elif line.startswith(b'runtime-stats '):
            runtime = t['pairs'](line)
            row = {k:runtime[k.replace('_','-')] for k in RUNTIME}
            need(row['retired'] <= 12000000000 and row['calls'] <= 1650000, 'limits')
        elif line.startswith(b'fixed-cache-stats '):
            cache = t['pairs'](line)
            need(tick <= cache['emit_success'] < tick+10000, 'sync bracket')
            rows.append(dict(row,end=end,**{k:cache[k] for k in t['CACHE']}))
    need(budgets == 1, 'budget count')
    ends = [r['end'] for r in rows]
    for cut in cuts.values():
        idx = bisect_right(ends,cut['runner_bytes'])-1
        need(idx == cut['pair'] and all(rows[idx][k] == cut[k] for k in ('retired','calls')),
             'discrete counter boundary')
    return rows,counters,dict(check,sync_markers=tick//10000)


def dispersion(periods, key):
    values = [1000*p[key]/p['retired'] for p in periods]
    return {k:round(value,6) for k,value in dict(min=min(values), max=max(values),
            mean=statistics.fmean(values), population_sd=statistics.pstdev(values)).items()}


def analyze(data, cuts, refs):
    t,g6,g7,baseline = refs
    rows,counters,verified = series(data,cuts,t)
    def span(a,b):
        return g6['period'](rows,a,b,counters)
    periods = [span(i-1,i) for i in range(1,len(rows))]
    idx = {k:v['pair'] for k,v in cuts.items()}
    def interval(start,end):
        a,b = idx[start],idx[end]
        d = span(a,b)
        return dict(start=start,end=end,**d,**g6['rates'](d),periods=b-a,
                    emitter_calls_per_1000=round(1000*d['emitter_calls']/d['retired'],3),
                    per_period_per_1000={k:dispersion(periods[a:b],k)
                                         for k in ('emitter_calls','emit_success')})
    poll = [interval(a,b) for a,b in zip(idx,list(idx)[1:])]
    before = span(0,idx['dispatch'])
    total = span(0,idx['ready'])
    for table in (periods,[before]+poll):
        g7['conserve'](table,total,counters)
    keys = 'first_pair last_pair retired calls elapsed_ns ips emits_per_1000 lookup_hit_pct'.split()
    comparison = []
    for a,b,expected in zip(baseline['stages'][-4:-1],poll,('pending_1','pending_2','pending')):
        need(a['end']==expected,'G07 cut')
        def brief(d):
            return dict({k:d[k] for k in keys},
                        emitter_calls_per_1000=round(1000*d['emitter_calls']/d['retired'],3))
        comparison.append(dict(end=b['end'],g07=brief(a),g08=brief(b)))
    return dict(schema='native16-g08-ready-prefix-v1',timeline_sha256=TIMELINE,
                g06_helpers_sha256=G06,g07_helpers_sha256=G07,g07_summary_sha256=BASE,
                cuts=cuts,verified=verified,final_pairs=0,periods_sha256=sha(encode(periods)),
                through_dispatch=before,through_ready=total,intervals=poll,
                dispatch_to_ready=interval('dispatch','ready'),
                split_at_third_poll=[interval('dispatch','pending_3'),interval('pending_3','ready')],
                matching_labels_only=comparison,workload_equivalence_verified=False),periods


def reproduce(args):
    refs = references(args.timeline,args.evidence)
    data = read(args.runner,*RUNNER['ready'])
    meta = [read(path,65536,spec[-1]) for path,spec in zip(args.snapshots,CUTS)]
    result,periods = analyze(data,anchors(data,meta,CUTS,RUNNER),refs)
    before = result['through_dispatch']
    need((before['elapsed_ns'],before['lookups'],before['misses'],before['miss_pc'],before['emitter_calls'])
         == (7909335472348,1989846337,749769628,740415374,758969640), 'dispatch controls')
    need([(d['elapsed_ns'],d['emit_success']) for d in result['intervals'][:4]] ==
         [(822532437134,92682197),(745463263882,78490624),
          (655538771260,67609006),(479967150703,50046233)], 'published poll controls')
    return periods if args.periods else result


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--timeline', required=True, type=Path)
    cli.add_argument('--evidence', type=Path, default=HERE.parent)
    cli.add_argument('--periods',action='store_true',help='emit numeric deltas only')
    cli.add_argument('runner',type=Path)
    cli.add_argument('snapshots',type=Path,nargs=7,metavar='snapshot')
    try:
        sys.stdout.buffer.write(encode(reproduce(cli.parse_args())))
    except (OSError,ValueError,TypeError,KeyError,IndexError,ArithmeticError,RecursionError):
        sys.exit('G08 prefix verification failed')
