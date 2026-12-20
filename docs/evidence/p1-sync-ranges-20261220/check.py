#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolated dense sync coverage on synthetic ARM functions only."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
PINS = {
    'source/native_code.c':'36886fca486f88e96c417398407bf6320d472e475e28ed795fd0177f13e2a7ff',
    'source/native_code_fixed_internal.h':'0e057905ecd04dde459297125376514e33e60c7ab068cd6d1871d18166e5330e',
    'source/x64_native_fixed_cache.h':'9f071727f32d10eecc0e0ea22f0a54a6bc8587198349b39f3c51add7fe69c157',
    'source/x64_native_fixed_cache_dense.h':'f4af67d6cd9e2ceb315183a2d045866b2c3fab64b47c955c49fc4d00c3d615db',
    'tests/x64_native_fixed_cache_config.h':'52dbc323d36c4a67a6e8fbefa304389ca05e5eae6b533c563a02db94a3794b18',
    'tests/x64_native_fixed_cache_arena.c':'daacdf9f9e322f6462b3188a318a4e2f3e5647d0c4f0c1e5361ec4ac4e7469df',
    'include/skrillex/native_code.h':'93f4fe3122b4251b82bcc4e2580d06b2878da02f42943a5c51facad73cce13de',
    'include/skrillex/usir.h':'951836de1dc57ec33fd344d1aa1b53b228279ef897a61deca150d5d24b853ddd',
}
PATCH = '30a464266bca90784b17e73941839a40957e0566c19aac142ff1b3748ce207ac'
FLAG = '-DSKR_DIAGNOSTIC_SYNC_RANGES=1'
DENSE = '-DSKR_X64_FIXED_CACHE_DENSE=1'
TESTS = ['mixed','small','wide','noncanonical']


def need(cond, message):
    if not cond:
        raise ValueError(message)


def events(name):
    if name == 'mixed':
        return [(0,60),(0,64),(0,68),(0,68),(0,68),(0,68),
                (1535,4096),(1535,4096),(1,124),(1,128),(1,132),
                (1536,4112),(1536,65536),(1536,4112)]
    if name == 'noncanonical':
        return [(0,64)]
    return [(0,60 if name == 'small' else 132)]*9999 + [(0,64)]


def oracle(name, d, i):
    seq = events(name)
    if name == 'noncanonical':
        seq = []
    def lines(width):
        seen, total = set(), 0
        for slot,n in seq:
            start = slot*4096
            ids = range(start//width, (start+n-1)//width+1)
            total += len(ids)
            seen.update(ids)
        return total,len(seen)
    dv,du = lines(d)
    iv,iu = lines(i)
    payload = [n for s,n in seq]
    pe = [68,68,4096] if name == 'mixed' else []
    maxima = {}
    for s,n in seq:
        maxima[s] = max(maxima.get(s,0),n)
    return dict(version=1,dline=d,iline=i,calls=len(seq),bytes=sum(payload),
                d_lines=dv,i_lines=iv,large_calls=sum(n>4096 for n in payload),
                large_bytes=sum(n for n in payload if n>4096),pe_calls=len(pe),pe_bytes=sum(pe),
                slots=len(maxima),distinct_bytes=sum(maxima.values()),distinct_d=du,distinct_i=iu,
                invalid=int(not seq),saturated=0)


def parse(line):
    need(re.fullmatch(r'sync-ranges(?: [a-z_]+=(?:0|[1-9][0-9]*))+',line), 'bad record')
    pairs = [p.split('=') for p in line.split()[1:]]
    record = {k:int(v) for k,v in pairs}
    need(len(pairs) == len(record), 'duplicate statistic')
    return record


def evaluate(case, stdout, stderr, geometry):
    calls = len(events(case))
    pe,hits,refused = (3,128,8) if case == 'mixed' else (0,0,0)
    need(stdout == f'fresh={calls-pe} hits={hits} mismatches={pe} refused={refused}\n',
         'invocation controls')
    rows = stderr.splitlines()
    marker = ['native syncs=10000 last_size=64'] if calls == 10000 else []
    last = f'native replay total syncs={calls}'
    if not geometry:
        need(rows == marker+[last], 'unmodified diagnostic stream')
        return
    need(len(rows) == len(marker)+2 and rows[:-2] == marker and rows[-1] == last, 'sync controls')
    r = parse(rows[-2])
    need(r == oracle(case, *geometry), 'independent geometry or provenance')
    if case == 'noncanonical':
        need(r['invalid'] == 1, 'accepted out-of-model geometry')
        return
    need(r['calls'] == calls and not (r['invalid'] or r['saturated']), 'integrity flag')
    return dict(**r, d_revisits=r['d_lines']-r['distinct_d'],
                i_revisits=r['i_lines']-r['distinct_i'],
                fresh_bytes=r['bytes']-r['pe_bytes'], same_pe_hits=hits)


def check(src,out):
    env = dict(PATH='/usr/bin:/bin',LC_ALL='C',TMPDIR=str(out))
    def call(args, **kw):
        return subprocess.run(args,cwd=out,env=env,check=True,timeout=25,
                              stdout=subprocess.PIPE,**kw)
    for name,pin in PINS.items():
        data = (src/name).read_bytes()
        need(hashlib.sha256(data).hexdigest() == pin, 'source '+name)
        dst = out/name
        dst.parent.mkdir(exist_ok=True,parents=True)
        dst.write_bytes(data)
    flags = ['-O2','-Wall','-Wextra','-Werror','-Wpedantic','-std=c11','-D_GNU_SOURCE',
             '-UNDEBUG','-Iinclude','-I'+str(src/'include'),'-Itests','-Isource',
             '-include','tests/x64_native_fixed_cache_config.h','-DSKR_X64_FIXED_CACHE_2WAY=1']
    def build(geometry=None):
        opts = [FLAG,f'-DSKR_SYNC_DLINE={geometry[0]}',f'-DSKR_SYNC_ILINE={geometry[1]}'] if geometry else []
        call(['aarch64-linux-gnu-gcc','-static','-mcpu=cortex-a57',*flags,DENSE,*opts,
              'source/native_code.c','tests/x64_native_fixed_cache_arena.c',HERE/'fixture.c','-o','fixture'])
        for fn,instructions in [('skr_native_code_execute_fixed_hit',['isb']),
                                ('__aarch64_sync_cache_range',['dc cvau','dsb','ic ivau','isb'])]:
            data = call(['aarch64-linux-gnu-objdump','-d','--disassemble='+fn,'fixture']).stdout.decode()
            words = ' '.join(data.split())
            need(all(instr in words for instr in instructions), 'missing synchronization instruction')
        rows = {}
        for case in TESTS:
            p = call(['qemu-aarch64','-cpu','cortex-a57','./fixture',case],stderr=subprocess.PIPE)
            row = evaluate(case,p.stdout.decode(),p.stderr.decode(),geometry)
            if row:
                rows[case] = row
        return rows
    build()
    patch = (HERE/'sync-ranges.patch').read_bytes()
    need(hashlib.sha256(patch).hexdigest() == PATCH, 'patch identity')
    call(['patch','--batch','--forward','--fuzz=0','-p1'],input=patch)
    build()
    for opts,reason in [([FLAG],b'hosted dense adapter'),([DENSE,FLAG[:-1]+'0'],b'hosted dense adapter'),
                        ([DENSE,FLAG,'-DSKR_SYNC_ILINE=48'],b'modeled line widths'),
                        ([DENSE,FLAG,'-DSKR_SYNC_DLINE=8192'],b'modeled line widths')]:
        p = subprocess.run(['gcc',*flags,*opts,'-fsyntax-only','tests/x64_native_fixed_cache_arena.c'],
                           env=env,cwd=out,capture_output=True,timeout=15)
        need(p.returncode and reason in p.stderr, 'negative configuration')
    call(['gcc',*flags,DENSE,FLAG,'-fsanitize=undefined','-fno-sanitize-recover=all',
          HERE/'bounds.c','-o','bounds'])
    call(['./bounds'])
    runs = [build(pair) for pair in [(64,64),(32,128)]]
    return dict(synthetic_only=True,patch_sha256=PATCH,same_legacy_markers=True,negative_builds=4,
                rejected_noncanonical_observation=True,amd64_ubsan_bounds=True,
                qemu_cortex_a57_cases=16,observer_bytes_amd64=3152,runs=runs)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('source',type=Path)
    args = cli.parse_args()
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    os.nice(19)
    for k,cap in ((resource.RLIMIT_AS,512*1024**2),(resource.RLIMIT_CORE,0),
                  (resource.RLIMIT_CPU,30),(resource.RLIMIT_FSIZE,8*1024**2)):
        resource.setrlimit(k,(min(x for x in (*resource.getrlimit(k),cap)
                                  if x != resource.RLIM_INFINITY),resource.getrlimit(k)[1]))
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        print(json.dumps(check(args.source.resolve(strict=True), Path(tmp)),sort_keys=True,indent=2))
