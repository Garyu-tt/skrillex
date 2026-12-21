#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolated synthetic cache diagnostics. No guest, native JIT or runtime build."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
PINS = {
    'source/x64_run.c':'b42098b92464c03e92a35a88de5076867ddffed768a1bc4af03d97288961293c',
    'source/x64_native_fixed_cache.h':'9f071727f32d10eecc0e0ea22f0a54a6bc8587198349b39f3c51add7fe69c157',
    'include/skrillex/x64_fixed_cache_stats.h':'cba679d2fe996bd080aa48b634d01fdf67270268e10fa2d339c07582e9edb07a',
    'tools/linux/replay.c':'583dd05edcc57d7d305783a909101acdc1c196ce76474ea54cc0db47a2bd940c',
    'tools/linux/replay_stats.h':'0402ae1b065167de6309f09b5456da7dcae6e5d3d7439bd8f5e0946a8055da1b',
}
PATCH = '742beaab0912579a1d01b01ad0526360ad08fb73311f90dad21fdd3b05944d6f'
FIELDS = 'paged_full paged_full_bytes eligible_full earlier_way staged shorter_bytes ad_restores extra_probe_bytes'.split()
AHEAD = '-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1'
DIAG = '-DSKR_DIAGNOSTIC_MEMORY_CANDIDATES=1'
DENSE = '-DSKR_X64_FIXED_CACHE_DENSE=1'
FIXED = '-DSKR_DIAGNOSTIC_FIXED_CACHE=1'
CPU = ['-DSKR_DIAGNOSTIC_' + f for f in ('TRACK_OS_XMM', 'X87_SOFTFLOAT', 'SSE_SOFTFLOAT',
                                        'SSE_UNMASKED', 'PROBE_AMD64_V1')]
ADAPTER = ['-DSKR_REPLAY_' + f for f in ('INSTALLED1280', 'NET_USER', 'GPU_VIRGL', 'INPUT_EVDEV',
                                        'KERNEL_ZSTD', 'HOST_OUTPUT')]


def require(cond, label):
    if not cond:
        raise ValueError(label)


def compare(outputs, ways):
    def parse(text):
        rows = [line.split() for line in text.splitlines()]
        d = {k: list(map(int,v)) for k,*v in rows}
        require(len(d) == len(rows), 'duplicate row')
        return d
    plain, inactive, active, ahead = map(parse, outputs)
    require(plain == inactive, 'disabled baseline')
    size = plain.pop('size')[0]
    extra = active.pop('size')[0] - size
    require(extra == 64 and ahead.pop('size') == [size], 'unintended footprint')
    total = active.pop('total')
    require(plain.keys() == active.keys() == ahead.keys() and len(plain) == 17, 'trace list')
    require(total == [sum(row[j] for row in active.values()) for j in range(5,13)], 'accumulation')
    for label,row in active.items():
        require(row[:5] == plain[label] and len(row) == 13, 'baseline decisions')
        full, copied, eligible, earlier, staged, shorter, restore, extra_bytes = row[5:]
        require(full == row[3] and 0 <= earlier+staged <= eligible <= full, 'coverage')
        require(bool(eligible) == (label in ('warm','restore','exact','exact_short','partial',
                                            'early_changed','early_match','early_short','fault')), 'eligible')
        require(bool(earlier) == label.startswith('early_'), 'earlier way')
        require(bool(staged) == (eligible and not earlier and label != 'fault'), 'stage')
        require(bool(restore) == (label in ('restore','exact_short')), 'A-bit restore')
        require(copied == (dict(short=16, exact=17, exact_short=17, partial=40, early_short=17)
                           .get(label,960) if full else 0), 'copied length')
        if staged:
            require(ahead[label][1:5] == [ways-1,1,0,0], 'counterfactual hit')
            require(row[0]-ahead[label][0] == shorter-extra_bytes, 'copied byte delta')
        else:
            require(shorter == extra_bytes == restore == 0, 'unscored cases')
    require(plain['beyond'][4] and ahead['beyond'][2], 'unscored conversion from miss')
    require(plain['different'][4] and ahead['different'][4], 'changed prefix fallback')
    require(ahead['early_match'][1] == 0 and plain['early_match'][1] == ways-1, 'way change')
    require(ahead['early_short'][0] == 34, 'failed speculative short probe')
    require(total[0] == 14 and total[2:] == [9,3,5,966,2,34], 'synthetic control totals')
    return dict(ways=ways, synthetic_cases=len(plain), stats_bytes=size, extra_stats_bytes=extra,
                measured_subset_model_bytes_avoided=total[5]-total[7], **dict(zip(FIELDS,total)))


def check(root, out):
    env = dict(PATH='/usr/bin:/bin', LC_ALL='C', TMPDIR=str(out))
    def call(args, **kw):
        return subprocess.run(args,cwd=out,env=env,check=True,timeout=35,
                              stdout=subprocess.PIPE,**kw).stdout.decode()
    for name,pin in PINS.items():
        data = (root/name).read_bytes()
        require(hashlib.sha256(data).hexdigest() == pin, 'changed '+name)
        dst = out/name
        dst.parent.mkdir(parents=True,exist_ok=True)
        dst.write_bytes(data)
    patch = (HERE/'memory-candidates.patch').read_bytes()
    require(hashlib.sha256(patch).hexdigest() == PATCH, 'patch identity')
    call(['patch','--batch','--forward','--fuzz=0','-p1'], input=patch)
    flags = ['-std=c11','-Wall','-Wextra','-Wpedantic','-Werror','-D_GNU_SOURCE','-UNDEBUG',
             '-include',root/'tests/x64_native_fixed_cache_config.h']
    inc = ['-I'+str(root/d) for d in ('source','include','tools/linux','tests')]
    local = ['-Isource','-Iinclude','-Itools/linux']
    arm = ['aarch64-linux-gnu-gcc','-fsyntax-only','-mcpu=cortex-a57',*flags,*local,*inc,*CPU,
           *ADAPTER,'-DSKR_X64_SYSTEM_CANONICAL_PAIR']
    for opts in ([FIXED,DIAG], [DENSE,DIAG], [DENSE,FIXED,DIAG,AHEAD], [DENSE,FIXED,DIAG[:-1]+'0']):
        p = subprocess.run([*arm,'-DSKR_X64_FIXED_CACHE_2WAY=1',*opts,'source/x64_run.c'],
                           cwd=out,env=env,capture_output=True,timeout=30)
        require(p.returncode and b'memory candidates require' in p.stderr, 'negative gate')
    results = []
    for ways in (2,4):
        profile = [DENSE,FIXED,f'-DSKR_X64_FIXED_CACHE_{ways}WAY=1']
        outputs = []
        for variant in (None, '', DIAG, AHEAD):
            opts = [variant] if variant else []
            if variant is not None:
                call([*arm,*profile,*opts,'source/x64_run.c','tools/linux/replay.c'])
            path = inc if variant is None else local+inc
            call(['gcc','-O1','-fsanitize=undefined','-fno-sanitize-recover=all',
                  *flags,*path,*profile,*opts,HERE/'trace.c','-o','trace'])
            outputs.append(call(['./trace']))
        results.append(compare(outputs,ways))
    return dict(patch_sha256=PATCH, synthetic_only=True, arm_syntax_profiles=6,
                rejected_profiles=4, amd64_ubsan_traces=8, results=results)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('source',type=Path)
    args = cli.parse_args()
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    os.nice(19)
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        print(json.dumps(check(args.source.resolve(strict=True), Path(tmp)), sort_keys=True, indent=2))
