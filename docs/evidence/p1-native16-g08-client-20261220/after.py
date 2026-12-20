#!/usr/bin/env python3
"""Replay G08 after READY from public totals or a single sealed terminal runner."""
import argparse
from bisect import bisect_right
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
READY = '198104a73dca27be8c8c5f1bb030a88121783630bd48c5a4d65bc78b78c2225e'
CLOSED = 'eebd5b6c9db4eeba084c35efc8082ebbe54bc20a27f7de98e08b42230aadb9bb'
HELPER = 'fcbf00e508aae997c3f85e2495cce0359b1b6dfb85c5e42dfa21062ea105590c'
# Last complete pair in each byte prefix. These times identify observations.
# They are not timestamps of a guest operation. Adjacent pairs can coincide.
CUTS = (
    ('ready', '17:52:26.869092', 5149483,
     '76a7025bf5d40843078a53e203d04c4844655eee6af79626c5cad15425022f60',
     'f7d15a0cbb0963a37dd5e5aef5baf8b7e567a7a368330b74dc31a9a5dc67aa4c'),
    ('after_delivery', '17:53:26.359571', 5178489,
     'b6a67c51322093c53a8097d4ffb8e1e21350c7f86c74c91a5a637fb01a441789',
     '92ab1550e24513812b773781949d8cf2a44bba8dfdadce49c09657d3af678578'),
    ('authenticated', '18:37:55.669799', 6407381,
     '6201461220a04a3353536e9b66e595b4f4f06d7541a69b91a6a9a9adbd0f760a',
     '688280246f89eb47670d3fefdc47d23c04857fe3e5c02c0ffffbb9d01caa82dd'),
    ('boundary', '18:37:57.564868', 6409259,
     'a8d1e19d187bd16dafc0a48f5940b600fbeaef5d7bb5d6414edc71e7f3f849da',
     '6b1068c80bfeacba5422b377ddf46bff520978cd9249a96661ddade01b709a76'),
    ('later', '18:39:16.291869', 6447213,
     '971d6f73784ef7cb062cc3c636e9be47ed9d7e798648b780220df9cb76aab7e9',
     'ae25b58957ba1d30bde855ff574d5f6673c6bb6975cc1f733f99833062edf54e'),
)


def need(ok, what):
    if not ok:
        raise ValueError(what)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def encode(obj):
    return (json.dumps(obj, indent=2, sort_keys=True, allow_nan=False)+'\n').encode('ascii')


def references(evidence):
    path = evidence/'p1-native15-g07-profile-20261220'/'cost.py'
    need(path.is_file() and not path.is_symlink() and path.stat().st_size <= 65536, 'helper')
    raw = path.read_bytes()
    need(sha(raw) == HELPER, 'helper seal')
    lib = dict(__file__=str(path), __name__='reference')
    exec(compile(raw,'cost.py','exec'),lib)
    parser = lib['pinned'](evidence/'p1-native11-g03-profile-20261220'/'runner_slices.py',lib['PARSER'])
    g6 = lib['pinned'](evidence/'p1-native14-g06-profile-20261220'/'cost.py',lib['HELPERS'])
    return lib,parser,g6


def overview(d):
    fields = ('first_pair last_pair elapsed_ns retired calls lookups hit_prefix hit_full misses miss_pc '
              'miss_empty emit_success emitter_calls overflow_retries overflow_executions lift_failures').split()
    out = {k:d[k] for k in fields}
    out['misses_without_emit_attempt'] = d['misses']-d['emit_attempts']
    out['empty_minus_retries'] = d['miss_empty']-d['overflow_retries']
    out['ips'] = round(10**9*d['retired']/d['elapsed_ns'])
    out['lookup_hit_pct'] = round(100*(d['hit_prefix']+d['hit_full'])/d['lookups'],5) if d['lookups'] else None
    for key in ('lookups','misses','emit_success','emitter_calls','overflow_retries'):
        out[key+'_per_1000'] = round(1000*d[key]/d['retired'],6)
    return out


def decompose(a,b):
    # misses per 1,000 = lookup density * miss fraction.
    # Split the interaction symmetrically. Exact rational arithmetic until display.
    x,y = [Fraction(1000*d['lookups'],d['retired']) for d in (a,b)]
    p,q = [Fraction(d['misses'],d['lookups']) for d in (a,b)]
    density = (y-x)*(p+q)/2
    fraction = (q-p)*(x+y)/2
    need(density+fraction == y*q-x*p,'rate identity')
    return dict(delta_misses_per_1000=round(float(y*q-x*p),6),
                lookup_density_term=round(float(density),6),
                miss_fraction_term=round(float(fraction),6))


def final(runner):
    out = dict(runner['final_fixed'])
    out.update({k.replace('-','_'):v for k,v in runner['final_runtime'].items() if k != 'status'})
    out['results'] = out['calls']
    return out


def endpoints(refs,ready,closed):
    lib,parser,g6 = refs
    r = closed['runner']
    start,end = ready['through_ready'],final(r)
    counters = parser['COUNTERS']
    need(ready['final_pairs'] == 0 and ready['verified']['pairs'] == start['last_pair'] == 789
         and (ready['cuts']['ready']['runner_bytes'],ready['cuts']['ready']['runner_sha256'],
              ready['cuts']['ready']['snapshot_sha256']) == CUTS[0][2:], 'READY')
    need(closed['terminal_checkpoint'] and closed['raw_status']==3 and
         r['status']==r['final_runtime']['status']==5 and r['stop']=='unsupported guest instruction'
         and r['fingerprint_bytes']==15 and r['progress_samples']==999 and
         r['paired_runtime_and_fixed_samples']==1000 and set(end)==set(counters),'closure')
    d = g6['period']([start,end],0,1,counters)
    d.update(first_pair=start['last_pair']+1,last_pair=r['paired_runtime_and_fixed_samples'])
    lib['balance'](d)
    before = ready['dispatch_to_ready']
    return dict(schema='native16-g08-after-ready-v1',ready_sha256=READY,closure_sha256=CLOSED,
                parser_sha256=lib['PARSER'],g06_helpers_sha256=lib['HELPERS'],g07_helpers_sha256=HELPER,
                terminal_runner=closed['terminal_files']['runner.log'],
                pre_ready_reference=overview(before),ready_to_stop=overview(d),
                dispatch_ready_vs_ready_stop=decompose(before,d),
                raw_status=closed['raw_status'],runner_status=r['status'],
                stop_record_sha256=r['stop_record_sha256'],fingerprint_sha256=r['fingerprint_sha256'],
                gpu_whole_run=dict(virgl_close=r['gpu_close'],**{k:r[k] for k in
                    ('swaps','resource_frames','cursor_frames','clear_frames','readbacks','imports',
                     'capture_request_logged','gpu_submit_stats_present')}),
                guest_client_frame_verified=False,runner_replayed=False)


def cuts(data,rows,specs):
    ends = [r['end'] for r in rows]
    markers = [m.end() for m in re.finditer(rb'^native syncs=[0-9]+ last_size=[0-9]+\n',data,re.M)]
    need(len(markers)*10000==rows[-1]['tick'],'marker count')
    result = {}
    last = 0
    for label,time,n,h,meta in specs:
        need(last < n < ends[-1] and sha(memoryview(data)[:n])==h,'nested prefix')
        i = bisect_right(ends,n)-1
        need(i>0 and label not in result,'cut index')
        a,b = rows[i:i+2]
        complete = bisect_right(markers,n)
        # If a cut splits a marker, conservatively include its next bucket.
        partial = data[data.rfind(b'\n',0,n)+1:n]
        extra = int(bool(partial) and (partial.startswith(b'native syncs=') or b'native syncs='.startswith(partial)))
        lo = max(a['emit_success'],complete*10000)
        hi = min(b['emit_success'],(complete+1+extra)*10000-1)
        need(lo<=hi,'marker bracket')
        result[label] = dict(observed_utc='2026-12-20T'+time+'Z',snapshot_sha256=meta,runner_bytes=n,
            runner_sha256=h,pair=i,retired=a['retired'],calls=a['calls'],elapsed_ns=a['elapsed_ns'],
            next_pair_retired=b['retired'],complete_sync_markers=complete,
            extra_emits_in_log_bracket=[lo-a['emit_success'],hi-a['emit_success']])
        last = n
    return result


def gpu(data, n, final_end, r):
    # G08 has a ready resource at 1567 and just a clear during teardown.
    tail = data[n:]
    frames = list(re.finditer(rb'^native-presenter frame=.*$',tail,re.M))
    need(len(frames)==1 and n+frames[0].start()>=final_end,'unexpected post-READY swap')
    last = frames[0][0]
    need(re.fullmatch(rb'native-presenter frame=1568 producer=\d+ consumer=\d+ resource=0 cursor=\d+ '
        rb'readback=0 kind=clear cause=reset resource_frames=1564 cursor_frames=1 clear_frames=3',last),
        'teardown clear')
    previous = data[:n].split(b'\nnative-presenter frame=')[-1].split(b'\n')[0]
    need(previous.startswith(b'1567 producer=1567 consumer=1567 ') and
         previous.endswith(b' readback=0 kind=resource cause=flush resource_frames=1564 cursor_frames=1 clear_frames=2'),
         'ready resource')
    need(b'native-presenter capture=requested' not in tail and b'native-presenter import ' not in tail,
         'unexpected later capture or import')
    close = re.findall(rb'^gpu-virgl close-ok=.*$',tail,re.M)
    need(len(close)==1 and close[0]==('gpu-virgl '+' '.join(k+'='+str(r['gpu_close'][k]) for k in
        ('close-ok','contexts-created','contexts-destroyed','fences','commands','rejected',
         'backend-failures','fence-waits','polls','copied-from-guest','copied-to-guest'))).encode(),'GPU close')
    return dict(ready_producer=1567,post_ready_resource_frames=0,post_ready_cursor_frames=0,
                teardown_reset_clears=1,post_ready_readbacks=0,per_interval_virgl_counts_available=False)


def distribution(periods):
    # Full progress intervals only. Final short tail is reported separately.
    high = sorted(periods,key=lambda d:Fraction(d['overflow_retries'],d['retired']),reverse=True)
    total = sum(d['overflow_retries'] for d in high)
    count = (len(high)+9)//10
    return dict(full_periods=len(high),full_retries=total,top_count=count,
                top_retries=sum(d['overflow_retries'] for d in high[:count]),
                peak=overview(high[0]),net_empty_minus_retries=sum(d['miss_empty'] for d in high)-total,
                largest_absolute_period_gap=max(abs(d['miss_empty']-d['overflow_retries']) for d in high))


def replay(data,runner,ready,refs,specs=CUTS):
    lib,parser,g6 = refs
    rows,budget = parser['parse'](data)
    keys = parser['COUNTERS']
    end = len(rows)-1
    need(data.endswith(b'\n') and b'\r' not in data and budget == dict(profile='graphics-boot-budget',
         requested=12000000000,retired_limit=12000000000,max_calls=1650000,call_limit=1650000),'budget')
    need(end==runner['paired_runtime_and_fixed_samples']==runner['progress_samples']+1 and
         rows[-1]['tick']==runner['sync_markers']*10000 and
         {k:rows[-1][k] for k in keys}==final(runner),'final counters')
    for i,(p,q) in enumerate(zip(rows,rows[1:]),1):
        step = q['retired']-p['retired']
        need(q['final']==int(i==end) and q['status'] in ((5,) if i==end else (6,12))
             and (0 < step < 8000000 if i==end else 8000000 <= step < 8008192)
             and step <= 8192*(q['calls']-p['calls']), 'progress order')
    stop = re.findall(rb'^stop=.*$',data,re.M)
    code = re.findall(rb'^guest-code-fingerprint .*$',data,re.M)
    need(len(stop)==len(code)==1 and sha(stop[0])==runner['stop_record_sha256'] and
         code[0].endswith((' window=15 length=15 complete=1 sha256='+runner['fingerprint_sha256']).encode()),
         'stop signature')
    checkpoints = cuts(data,rows,specs)
    points = {k:v['pair'] for k,v in checkpoints.items()}
    at = points['ready']
    def span(i,j):
        return g6['period'](rows,i,j,keys)
    periods = [span(i-1,i) for i in range(1,end+1)]
    need(span(0,at)==ready['through_ready'] and sha(encode(periods[:at]))==ready['periods_sha256']
         and checkpoints['ready']['complete_sync_markers']==ready['verified']['sync_markers'], 'READY series')
    stages = []
    distinct = [span(0,at)]
    points['stop'] = end
    for (a,i),(b,j) in zip(points.items(),list(points.items())[1:]):
        row = dict(start=a,end=b,pairs=j-i)
        if i<j:
            distinct.append(span(i,j))
            row.update(overview(distinct[-1]))
        stages.append(row)
    for table in (periods,distinct):
        lib['conserve'](table,span(0,end),keys)
    split = points['authenticated']
    post = span(split,end)
    need(points['after_delivery'] < split < end,'client interval')
    early = span(points['after_delivery'],split)
    return dict(cuts=checkpoints,stages=stages,runner_replayed=True,periods_sha256=sha(encode(periods)),
        ready_to_stop=overview(span(at,end)),authenticated_to_stop=overview(post),
        delivery_observation_to_auth_vs_auth_stop=decompose(early,post),
        post_ready_complete_periods=distribution(periods[at:-1]),terminal_remainder=overview(periods[-1]),
        gpu_after_ready=gpu(data,specs[0][2],rows[-1]['end'],runner))


def main(args):
    refs = references(args.evidence)
    read = refs[0]['read']
    ready = json.loads(read(args.evidence/'p1-native16-g08-ready-20261220'/'ready.json',65536,READY))
    closed = json.loads(read(args.closure,65536,CLOSED))
    report = endpoints(refs,ready,closed)
    if args.runner is not None:
        pin = report['terminal_runner']
        data = read(args.runner,pin['size'],pin['sha256'])
        need(len(data)==pin['size'],'runner length')
        detailed = replay(data,closed['runner'],ready,refs)
        need(report['ready_to_stop']==detailed['ready_to_stop'],'endpoint agreement')
        report.update(detailed)
    return report


if __name__=='__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--evidence',type=Path,default=HERE.parent)
    cli.add_argument('closure',type=Path)
    cli.add_argument('runner',type=Path,nargs='?')
    try:
        sys.stdout.buffer.write(encode(main(cli.parse_args())))
    except (OSError,ValueError,TypeError,KeyError,IndexError,ArithmeticError,RecursionError):
        sys.exit('G08 counter replay failed')
