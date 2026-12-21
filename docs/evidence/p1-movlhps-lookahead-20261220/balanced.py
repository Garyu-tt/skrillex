# SPDX-License-Identifier: GPL-3.0-or-later
"""Local QEMU control for the cost of the optional fixed-cache memory probe."""
import argparse
import itertools
import json
import os
from pathlib import Path
import random
import re
import resource
import statistics
import subprocess
import tempfile
import time

from pilot import compare as c

HERE = Path(__file__).resolve().parent
PILOT = HERE/'pilot'
ROUNDS = 4
SEED = 12082026
PAIRS = 4
need = c.need


def schedule():
    rng = random.Random(SEED)
    for cycle in range(ROUNDS):
        order = list(itertools.product((0, 1), repeat=3))
        rng.shuffle(order)
        for enabled, first, clear in order:
            yield dict(cycle=cycle, candidate=enabled, first=first, clear_first=clear)


def fixture():
    raw = (PILOT/'mixed.c').read_bytes()
    need(c.digest(raw) == '7ee181b3127a6a5363d32727ac176a74b14f00990980c95d28b3482b2bd4fd70', 'pilot C')
    need(c.digest((PILOT/'compare.py').read_bytes()) ==
         '708945e3357693bfa6ac22f5d1644d9a3ad362df11d998a7aa94c45f268b252b', 'pilot driver')
    marker = b'int main(int argc, char **argv)'
    need(raw.count(marker) == 1, 'entry')
    # Keep every counter, correctness check and clock boundary in batch() intact.
    return raw.split(marker)[0] + b'''int main(int argc, char **argv)
{
    if (argc == 1) {
        assert(remap_tests() == 0);
        checks();
        batch(0,0);
        batch(1,0);
        return 0;
    }
    assert(argc == 2 && (!strcmp(argv[1],"0") || !strcmp(argv[1],"1")));
    const unsigned start = argv[1][0] == '1';
    for (unsigned i=0; i<5; ++i) {
        const unsigned clear = start ^ (i & 1);
        batch(clear,1);
        batch(1-clear,1);
    }
    return 0;
}
'''


def run_child(out, mode, first):
    p = subprocess.run(['qemu-aarch64','-cpu','cortex-a57','./mixed'+str(mode),str(first)],
                       env=dict(PATH='/usr/bin:/bin', LC_ALL='C', TMPDIR=str(out)), cwd=out,
                       capture_output=True, text=True, timeout=100, check=True)
    need(re.fullmatch(r'native replay total syncs=[1-9][0-9]*\n',p.stderr), 'backend')
    rows = p.stdout.splitlines()
    need(len(rows) == 2*(PAIRS+1), 'bracket count')
    data = []
    for i in range(PAIRS+1):
        pair = rows[2*i:2*i+2]
        if first ^ (i & 1):
            pair.reverse()
        data.extend([list(row.values()) for row in c.parse('\n'.join(pair), mode, True)])
    return data


def run(repo):
    os.nice(19-os.nice(0))
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    for key,cap in ((resource.RLIMIT_CORE,0),(resource.RLIMIT_CPU,120),
                    (resource.RLIMIT_AS,768*1024**2),(resource.RLIMIT_FSIZE,32*1024**2)):
        cap = min(x for x in (cap,*resource.getrlimit(key)) if x!=resource.RLIM_INFINITY)
        resource.setrlimit(key,(cap,cap))
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        out = root/'build'
        out.mkdir()
        (root/'mixed.c').write_bytes(fixture())
        # The original driver copies mixed.c from its fixture directory.
        original = c.HERE
        try:
            c.HERE = root
            audit = c.experiment(repo, out, True, True, 0)
        finally:
            c.HERE = original
        binary = [c.digest((out/('mixed'+str(i))).read_bytes()) for i in (0,1)]
        need(binary[0] != binary[1], 'same variants')
        origin = time.monotonic_ns()
        trials = []
        for spec in schedule():
            trial = dict(spec, processes=[])
            for label in (spec['first'],1-spec['first']):
                mode = spec['candidate'] * label
                start = time.monotonic_ns() - origin
                rows = run_child(out, mode, spec['clear_first'])
                trial['processes'].append(dict(label=label, mode=mode, start_ns=start,
                                               end_ns=time.monotonic_ns()-origin, rows=rows))
            trials.append(trial)
    return dict(audit=audit, seed=SEED, fields=c.FIELDS, binary_sha256=binary, trials=trials)


def validate(doc):
    audit = doc['audit']
    need(audit['commit'] == c.REV and audit['tree'] == c.TREE and audit['executed'] is True
         and audit['syntax'] is True and audit['core_only'] is True and audit['timed_pairs'] == 0
         and audit['fixture_sha256'] == c.digest(fixture()), 'source or audit')
    need(audit['checked'] == [[dict(c.expected(a,b,128), thread_ns=0) for b in (0,1)]
                              for a in (0,1)], 'untimed controls')
    need(doc['fields'] == c.FIELDS and doc['seed'] == SEED, 'schema')
    hashes = doc['binary_sha256']
    need(len(hashes) == len(set(hashes)) == 2 and
         all(re.fullmatch('[a-f0-9]{64}', h) for h in hashes), 'binaries')
    last = -1
    for trial, spec in zip(doc['trials'], schedule(), strict=True):
        need({k:v for k,v in trial.items() if k != 'processes'} == spec, 'trial order')
        for p, label in zip(trial['processes'], (spec['first'],1-spec['first']), strict=True):
            mode = label*spec['candidate']
            need(p['mode'] == mode and p['label'] == label, 'wrong arm')
            need(last < p['start_ns'] < p['end_ns'], 'chronology')
            last = p['end_ns']
            need(len(p['rows']) == 2*(PAIRS+1), 'missing batch')
            for k, row in enumerate(p['rows']):
                need(all(type(v) is int for v in row) and row[-1] > 0 and
                     row[:-1] == list(c.expected(mode,k%2,8192).values()), 'batch counters')
            need(sum(r[-1] for r in p['rows']) <= p['end_ns'] - p['start_ns'], 'clock')


def analyze(doc):
    validate(doc)
    result = {}
    for candidate, description in enumerate(('same_binary','lookahead')):
        scenarios = {}
        for bit, state in enumerate(('set','cleared')):
            rows = []
            for t in doc['trials']:
                if t['candidate'] != candidate:
                    continue
                med = {p['label']:statistics.median(r[-1] for r in p['rows'][2+bit::2])
                       for p in t['processes']}
                rows.append((t['first'], t['clear_first'],100*(med[1]/med[0]-1)))
            values = [r[2] for r in rows]
            stats = dict(pairs=len(values), faster=sum(x<0 for x in values),
                         median_pct=round(statistics.median(values),3),
                         range_pct=[round(f(values),3) for f in (min,max)])
            for field, column in [('first_label',0),('first_A_clear',1)]:
                stats[field] = [round(statistics.median(r[2] for r in rows if r[column]==x),3)
                                for x in (0,1)]
            scenarios[state] = stats
        result[description] = scenarios
    return result


def unique(pairs):
    d = dict(pairs)
    need(len(d)==len(pairs), 'duplicate key')
    return d


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('record', type=Path)
    parser.add_argument('--run', type=Path, metavar='REPO')
    args = parser.parse_args()
    if args.run:
        need(not args.record.exists() and not args.record.is_symlink(), 'use a fresh output')
        record = run(args.run.resolve(strict=True))
        validate(record)
        with args.record.open('x') as out:
            out.write(json.dumps(record,separators=(',',':'))+'\n')
    print(json.dumps(analyze(json.loads(args.record.read_bytes(),object_pairs_hook=unique)),indent=2))
