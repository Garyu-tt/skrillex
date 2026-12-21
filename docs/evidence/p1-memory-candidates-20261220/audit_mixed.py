#!/usr/bin/env python3
"""Compare optional memory diagnostics with measured AArch64 executable-byte requests."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import resource
import subprocess
import tempfile
import types

DRIVER = '708945e3357693bfa6ac22f5d1644d9a3ad362df11d998a7aa94c45f268b252b'
FIXTURE = '7ee181b3127a6a5363d32727ac176a74b14f00990980c95d28b3482b2bd4fd70'
PATCH = '742beaab0912579a1d01b01ad0526360ad08fb73311f90dad21fdd3b05944d6f'
MEM = '-DSKR_DIAGNOSTIC_MEMORY_CANDIDATES=1'
KEYS = ('paged_full paged_full_bytes eligible_full earlier_way staged shorter_bytes '
        'ad_restores extra_probe_bytes').split()
INSERT = r'''
#ifdef SKR_DIAGNOSTIC_MEMORY_CANDIDATES
    assert(!counts.memory_overflow);
    printf("select %u",clear);
#define SHOW_EXTRA(name) printf(" %" PRIu64,counts.name);
    SKR_X64_MEMORY_STATS_FIELDS(SHOW_EXTRA)
#undef SHOW_EXTRA
    printf("\n");
#endif
'''


def check(ok, label):
    if not ok:
        raise ValueError(label)


def pinned(path, h):
    b = path.read_bytes()
    check(hashlib.sha256(b).hexdigest() == h, path.name)
    return b


def compare(lines, base, candidate):
    rows = [s for s in lines.splitlines() if s.startswith('select ')]
    check(len(rows) == len(base) == len(candidate) == 2, 'row counts')
    results = []
    for clear, s in enumerate(rows):
        check(re.fullmatch('select ' + str(clear) + r'(?: (?:0|[1-9][0-9]*)){8}', s), 'counters')
        d = dict(zip(KEYS, map(int, s.split()[2:])))
        n = base[clear]['calls']
        check(n == 128 and base[clear]['hit_full'] == n, 'population')
        check([d[k] for k in KEYS] ==
              [n, 960*n, n, 0, n, (1-clear)*943*n, clear*n, clear*17*n], 'field totals')
        predicted = d['shorter_bytes'] - d['extra_probe_bytes']
        measured = base[clear]['exec_bytes'] - candidate[clear]['exec_bytes']
        check(predicted == measured, 'signed difference')
        results.append(dict(clear_A=clear, counters=d, predicted=predicted, measured=measured))
    return results


def run(repo, patch, out):
    pilot = repo/'docs/evidence/p1-movlhps-lookahead-20261220/pilot'
    m = types.ModuleType('pilot')
    m.__file__ = str(pilot/'compare.py')
    exec(compile(pinned(pilot/'compare.py', DRIVER), m.__file__, 'exec'), m.__dict__)
    fixture = pinned(pilot/'mixed.c', FIXTURE)
    delta = pinned(patch, PATCH)
    env = dict(PATH='/usr/bin:/bin', LC_ALL='C', TMPDIR=str(out))
    cfg = m.checkout(repo, out, env)
    check((out/'mixed.c').read_bytes() == fixture, 'fixture copy')
    cc = cfg['CC'] + cfg['CPU'] + cfg['CACHE'] + cfg['ADAPTER']
    qemu = ['qemu-aarch64', '-cpu', 'cortex-a57']

    def call(*args, data=b'', observe=False, timeout=160):
        proc = subprocess.run(args, cwd=out, env=env, input=data, timeout=timeout, check=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE if observe else None)
        if observe:
            check(re.fullmatch(rb'native replay total syncs=[1-9][0-9]*\n', proc.stderr), 'syncs')
        return proc.stdout.decode('ascii')

    libs = ['build/aarch64/libskrillex-'+x+'.a' for x in ('x87-softfloat', 'softfloat')]
    call('make', '-s', '-j1', '-f', 'tools/build/x86_softfloat.mk', '-f',
         'tools/build/x87_softfloat.mk', 'CXXFLAGS=-O2', 'BUILD_DIR=build', *libs, timeout=420)
    sources = ['source/' + name + '.c' for name in cfg['CORE']]
    sources.append('tests/x64_native_fixed_cache_arena.c')
    original = {}
    for kind, flags in [('base', []), ('ahead', [cfg['OPTION']]), ('counter', [MEM])]:
        if kind == 'counter':
            call('git', 'apply', '--check', '--whitespace=error', '-', data=delta)
            call('git', 'apply', '--whitespace=error', '-', data=delta)
            trigger = '    assert(executable_bytes == one*n);'
            code = fixture.decode('ascii')
            check(code.count(trigger) == 1, 'insertion point')
            (out/'mixed.c').write_text(code.replace(trigger, INSERT + trigger))
        # Every translation unit uses the same stats layout, including the arena.
        objects = []
        for src in sources:
            obj = kind + '-' + Path(src).stem + '.o'
            check(obj not in objects, 'object name')
            call(*cc, *flags, '-c', src, '-o', obj)
            objects.append(obj)
        for label, src in [('bounds', 'tests/x64_native_fixed_cache_lookahead.c'), ('batch', 'mixed.c')]:
            exe = kind + '-' + label
            call(*cc, *flags, src, *objects, *libs, '-static', '-pthread', '-Wl,--gc-sections',
                 '-Wl,--wrap=skr_machine_ram_span', '-o', exe)
            result = call(*qemu, './' + exe, observe=True)
            if label == 'bounds':
                check('Memory boundary, changed ModR/M, exact span, tighter budget and page edges PASS'
                      in result.splitlines() and
                      'trial=2 native_polls=3 reference_polls=3 retired=2 hits=2 commits=1 retries=1'
                      in result.splitlines(), 'bounds and alias')
            else:
                original[kind] = m.parse(result, int(kind == 'ahead'), False)
                if kind == 'counter':
                    check(original[kind] == original['base'], 'fixed observations')
                    matches = compare(result, original['base'], original['ahead'])
    return dict(commit=m.REV, tree=m.TREE, tools=[call(t, '--version').splitlines()[0]
                for t in (cc[0], qemu[0])], patch_sha256=PATCH, profiles=original,
                comparison=matches, hardware=False, timing=False, workload='synthetic mixed core')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repo', type=Path)
    parser.add_argument('patch', type=Path)
    args = parser.parse_args()
    for key, cap in ((resource.RLIMIT_CORE, 0), (resource.RLIMIT_CPU, 150),
                     (resource.RLIMIT_AS, 768*1024**2), (resource.RLIMIT_FSIZE, 32*1024**2)):
        resource.setrlimit(key, (cap, cap))
    with tempfile.TemporaryDirectory() as d:
        report = run(args.repo.resolve(strict=True), args.patch.resolve(strict=True), Path(d))
    print(json.dumps(report, indent=2, sort_keys=True))
