# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify and summarize saved measurements. Never import or execute the harness."""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
from statistics import median, quantiles

ORIGINAL = '96c88792e1765bcbb5026e6ff36eed89a85e3ead9802060f9cab696905daef39'
FIXTURE = '7ee181b3127a6a5363d32727ac176a74b14f00990980c95d28b3482b2bd4fd70'
SCRIPT = '708945e3357693bfa6ac22f5d1644d9a3ad362df11d998a7aa94c45f268b252b'
META = {
    'commit': '19768100914f53e569cf37faef57a68dd1af2186',
    'tree': '01722923785318ffa17320880594a278dbf4f7df',
    'fixture_sha256': FIXTURE, 'core_only': True, 'executed': True, 'syntax': True,
    'retired_per_measurement': 32768,
    'order': 'alternating AB/BA, rows always [off,on] x [A set,A cleared]',
    'tools': ['aarch64-linux-gnu-gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0',
              'qemu-aarch64 version 10.2.1 (Debian 1:10.2.1+ds-1ubuntu4.3)']
}


def check(ok, label):
    if not ok:
        raise ValueError(label)


def unique(pairs):
    obj = {}
    for k,v in pairs:
        check(k not in obj, 'repeated field '+k)
        obj[k] = v
    return obj


def vector(seq, n):
    check(type(seq) is list and len(seq) == n, 'shape')
    return seq


def validate(doc):
    check(type(doc) is dict and set(doc) == set(META) | {
        'checked', 'timed_pairs', 'timed_raw_ns', 'median_change_pct'}, 'schema')
    for key, v in META.items():
        check(type(doc[key]) is type(v) and doc[key] == v, key)
    n = doc['timed_pairs']
    check(type(n) is int and n in (4,8,12), 'timed pairs')
    for a, scenarios in enumerate(vector(doc['checked'],2)):
        for clear, row in enumerate(vector(scenarios,2)):
            # Per-call constants from INC at the page end, one load, two XMM
            # moves and any required recheck. Verify all recorded fixture fields.
            byte_count = ((2882,3842),(1939,3859))[a][clear]
            spans = ((5,7),(5,9))[a][clear]
            expected = dict(ahead=a,clear_A=clear,calls=128,retired=512,
                native_blocks=256,executed_hits=256,hit_prefix=(128,256)[a],
                hit_full=(128,0)[a],full_fetches=(384,256)[a],
                fetch_ad_commits=128*clear,fetch_ad_retries=0,
                exec_bytes=128*byte_count,exec_spans=128*spans,thread_ns=0)
            check(row == expected and all(type(v) is int for v in row.values()),'fixture counts')
    for pair in vector(doc['timed_raw_ns'],n):
        for arm in vector(pair,2):
            for ns in vector(arm,2):
                check(type(ns) is int and 0 < ns < 60_000_000_000,'invalid thread time')
    for x in vector(doc['median_change_pct'],2):
        check(type(x) in (float,int) and math.isfinite(x),'invalid median')


def summarize(d):
    q = quantiles(d,n=4,method='inclusive')
    center = median(d)
    rounded = lambda seq: [round(x,3) for x in seq]
    return dict(paired_change_pct=rounded(d), lower=sum(x<0 for x in d), higher=sum(x>0 for x in d),
                min_q1_median_q3_max_pct=rounded([min(d),*q,max(d)]),
                median_abs_deviation_pp=round(median([abs(x-center) for x in d]),3),
                off_first_median_pct=round(median(d[0::2]),3),
                on_first_median_pct=round(median(d[1::2]),3))


def analyze(doc):
    validate(doc)
    rows = doc['timed_raw_ns']
    result = {'timed_pairs':len(rows)}
    for c,key in enumerate(('A_set','A_cleared')):
        change = [100*(on[c]/off[c]-1) for off,on in rows]
        stats = summarize(change)
        check(doc['median_change_pct'][c] == round(median(change),3), 'median mismatch')
        stats['slower_pair_numbers'] = [i+1 for i,x in enumerate(change) if x>0]
        stats['median_us_per_retired_instruction_off_on'] = [
            round(median([p[a][c] for p in rows])/32768/1000,4) for a in range(2)]
        before,after = [a[c] for a in doc['checked']]
        stats['requested_bytes_change_pct'] = round(100*(after['exec_bytes']/before['exec_bytes']-1),3)
        stats['requested_spans_change_pct'] = round(100*(after['exec_spans']/before['exec_spans']-1),3)
        result[key] = stats
    result['clear_vs_set_ratio_of_ratios'] = summarize([
        100*((on[1]*off[0])/(off[1]*on[0])-1) for off,on in rows])
    return result


def load(path, allow_new=False):
    check(path.is_file() and not path.is_symlink() and path.stat().st_size <= 65536, 'input')
    raw = path.read_bytes()
    seal = sha256(raw).hexdigest()
    check(allow_new or seal == ORIGINAL, 'historical input seal')
    document = json.loads(raw.decode('ascii'),object_pairs_hook=unique)
    return dict(source_sha256=seal,**analyze(document))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('record',type=Path)
    p.add_argument('--harness',type=Path,required=True)
    p.add_argument('--fresh',action='store_true',help='allow a new result with the same contract')
    args = p.parse_args()
    for file,h in (('compare.py',SCRIPT),('mixed.c',FIXTURE)):
        check(sha256((args.harness/file).read_bytes()).hexdigest() == h,'reviewed source '+file)
    print(json.dumps(load(args.record,args.fresh),indent=2))
