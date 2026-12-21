#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare three local AArch64 Ubuntu kernel controls. No guest execution."""
import argparse
import hashlib
import json
from pathlib import Path
import re

COW = '4135eac2e9507f8182d97c1de485bbb38e4a081755f21d794e58de2e6a47b8f7'


KERNEL_LOG = 'da6c014f11f07efb56d37c187d14f2c894c0fde6671cb70479d3b2b9ce8e8d77'
LIMIT = 67108864
GUEST = 'c3a3fbf8751296281807ea5141f938d8c457a189a746766679fd21187f7beb34'


def need(value, message):
    if not value:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def extract(line, key):
    fields = re.findall(r'(?:^| )'+key+r'=(0|[1-9][0-9]*)(?= |$)', line)
    need(len(fields) == 1, key)
    return int(fields[0])


def canonical(raw, mode, limit):
    need(mode in ('reference', 'counter', 'plan'), 'mode')
    need(raw.endswith(b'\n') and b'\r' not in raw, 'newlines')
    rows = raw.decode('ascii').splitlines()
    out, runtime, cache, extra = [], [], [], []
    ticks = 0
    prefix = 'fixed-cache-stats version=2 ' if mode == 'reference' else 'plan-cache-probe version=1 '
    for i, line in enumerate(rows):
        if line.startswith('runtime-stats '):
            elapsed = extract(line, 'elapsed-ns')
            need(elapsed > ticks and ' clock-valid=1 ' in line, 'clock')
            ticks = elapsed
            need(line.endswith(' counter-overflow=0 status=6 accounting-fault=0'), 'accounting')
            need(i+1 < len(rows) and rows[i+1].startswith(prefix), 'missing counters')
            runtime.append(line)
            out.append(line.replace('elapsed-ns='+str(elapsed)+' ', 'elapsed-ns=TIME '))
        elif line.startswith(('fixed-cache-stats ', 'plan-cache-probe ')):
            need(line.startswith(prefix) and runtime and rows[i-1] == runtime[-1], 'index')
            for key in ('retired', 'calls', 'final'):
                need(extract(runtime[-1],key) == extract(line,key), 'pair')
            need(extract(line,'overflow') == 0 and extract(line,'emit_failures') == 0, 'overflow or failures')
            emitted = extract(line,'emit_success')
            attempts = extract(line,'emit_attempts')
            retries = extract(line,'overflow_retries')
            large = extract(line,'overflow_executions')
            calls = extract(line,'emitter_calls')
            need(attempts == emitted and calls == attempts + retries, 'emitter partition')
            need(retries == (0 if mode=='plan' else large), 'retry partition')
            need(emitted + extract(runtime[-1],'cache-hits') == extract(runtime[-1],'native-blocks'), 'block partition')
            cache.append(line)
            view = line[len(prefix):].replace('emitter_calls='+str(calls)+' ', 'emitter_calls=CHECKED ')
            view = view.replace('overflow_retries='+str(retries)+' ', 'overflow_retries=CHECKED ')
            out.append('cache '+view)
        elif line.startswith('plan-check '):
            need(i+2 == len(rows) and mode!='reference', 'probe location')
            need(re.fullmatch(r'plan-check preflights=\d+ ops=\d+ bytes=\d+ large=\d+ large_bytes=\d+ digest=[0-9a-f]{64}',line), 'probe')
            extra.append(line)
        else:
            out.append(line)
    need(len(extra)==int(mode!='reference'), 'extra probe')
    need(len(runtime)==len(cache) and len(runtime)>=2, 'samples')
    positions=[extract(row,'retired') for row in runtime]
    need(positions==sorted(set(positions)) and positions[-1]==limit,'retired')
    need([extract(row,'final') for row in cache] == [0]*(len(cache)-1)+[1], 'final')
    need(out[-1]=='native replay total syncs='+str(emitted), 'sync count')
    need(out[-2]=='virtio-blk read=0 written=0 guest-flushes=0', 'disk')
    need(sum(row.startswith('stop=') for row in out)==1 and
         out[-7].startswith('stop=guest instruction budget exhausted ') and
         extract(out[-7],'retired')==limit, 'stop')
    meta = dict(runtime_rows=len(runtime),retired=limit,calls=extract(runtime[-1],'calls'),
                native_blocks=extract(runtime[-1],'native-blocks'), hits=extract(runtime[-1],'cache-hits'),
                synchronizations=emitted, overflow_executions=large,
                emitter_calls=calls, retries=retries, raw_sha256=sha(raw))
    if extra:
        row=extra[0]
        need(extract(row,'preflights') == calls and extract(row,'large') == large, 'preflight or large')
        meta.update(preflights=extract(row,'preflights'),usir_instructions=extract(row,'ops'),
                    bytes=extract(row,'bytes'),large_bytes=extract(row,'large_bytes'),
                    sequence_sha256=row.split('digest=')[-1])
        need(meta['bytes'] > meta['large_bytes'] >= large*4100 and
             meta['large_bytes'] <= large*65536, 'sync bytes')
    return ('\n'.join(out)+'\n').encode('ascii'), meta


def compare(samples, limit):
    result = {}
    common = None
    for name in ('reference','counter','plan'):
        data, info = canonical(samples[name],name,limit)
        if common is None:
            common = data
        need(common==data, 'log difference')
        result[name]=info
    need(limit==LIMIT and sha(common)==KERNEL_LOG,'pinned reference')
    a,b=result['counter'],result['plan']
    for key in ('bytes','large_bytes','sequence_sha256'):
        need(a[key] == b[key], 'sync mismatch')
    saved = a['preflights']-b['preflights']
    need(saved == a['overflow_executions'] > 0 and a['usir_instructions']>b['usir_instructions'], 'no overflow coverage')
    return dict(controls=result, normalized_sha256=sha(common), saved_preflights=saved,
                saved_usir_instructions=a['usir_instructions']-b['usir_instructions'],
                physical_speedup_measured=False)


def collect(root, limit):
    recordings = {}
    for mode in ('reference','counter','plan'):
        path=root/(mode+'-'+str(limit))
        need((path/'status.txt').read_bytes()==b'3\n', 'control completion')
        need(sha((path/'guest.log').read_bytes()) == GUEST, 'early kernel transcript')
        need(sha((path/'new-stock.cow').read_bytes()) == COW,'overlay')
        recordings[mode]=(path/'runner.log').read_bytes()
    return dict(compare(recordings,limit), guest_sha256=GUEST)


if __name__ == '__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('root',type=Path)
    cli.add_argument('limit',type=int)
    args=cli.parse_args()
    print(json.dumps(collect(args.root,args.limit),indent=2))
