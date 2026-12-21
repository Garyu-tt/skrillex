#!/usr/bin/env python3
"""Check all complete cases; no timing or trajectory extrapolation."""
import json
from pathlib import Path

def need(ok):
    if not ok:
        raise ValueError('incomplete or inconsistent cache comparison')

def text(name):
    return Path(name).read_text(encoding='ascii')

expected = {'stock_conflict':(160,5), 'same_pc_versions':(2,2),
            'mixed_conflict':(4,67), 'control':(4,4)}
out = dict(commit='8725ef5df3d32e8d699586880e7f425cba21dd72', emulator='qemu-aarch64 cortex-a57',
           synthetic=True, elapsed_time_measured=False, hardware_speedup_proved=False,
           rounds=32, configurations={})
for i,name in enumerate(('original','reverse')):
    layout = json.loads(text('layout-'+name+'.json'))
    need(layout['arena_used'] + layout['arena_free'] == 8388608)
    need(layout['replacement_bytes'] == (768,15368)[i] and layout['slots'] == 1536)
    for check,marker in [('lookahead','tighter budget and page edges PASS'),
                         ('bounds','simulated PE mismatch forces sync')]:
        need(marker in text(check+'-'+name+'.txt'))
    rows = text(name+'.txt').splitlines()
    for marker in ('NX-rejected-prefix','alias-A-commit-retry','data-fault-after-lookup',
                   'overflow-regeneration','host-emitter-failure','host-invocation-failure',
                   'lease, replacement reset','Dense observer: exact-fit'):
        need(any(marker in r and 'PASS' in r for r in rows))
    cases = {}
    for r in rows:
        if not r.startswith('{'):
            continue
        x = json.loads(r)
        k,path = x.pop('case'),x.pop('path')
        need(k in expected and path in ('prefix','full') and k not in cases.setdefault(path,{}))
        need(x['calls'] == (160 if k == 'stock_conflict' else 128))
        need(x['emissions'] == x['misses'] == x['syncs'] == expected[k][i])
        need(x['hits'] + x['misses'] == x['calls'])
        if path == 'prefix' and k == 'same_pc_versions':
            need(x['prefix_changed'] == 64)
        cases[path][k] = x
    need(all(set(cases[path]) == set(expected) for path in ('prefix','full')))
    out['configurations'][name] = dict(layout=layout,cases=cases)
for old,new in [('original','disabled'),('four-old','four-off')]:
    need(Path(old+'.o').read_bytes() == Path(new+'.o').read_bytes())
out['disabled_runner_objects_equal'] = ['dense-2way','dense-4way']
print(json.dumps(out,indent=2,sort_keys=True))
