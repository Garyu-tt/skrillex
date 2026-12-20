#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Native16 local core fixture. No private inputs, guest boot or production build."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import resource
import statistics
import subprocess
import tarfile
import tempfile

HERE = Path(__file__).resolve().parent
REV = '19768100914f53e569cf37faef57a68dd1af2186'
TREE = '01722923785318ffa17320880594a278dbf4f7df'
FIX = 'docs/evidence/p1-lookahead-remap-20261220'
FILES = ('include', 'source', 'tools/linux', 'tools/build', 'third_party/bochs-softfloat3e', 'tests', FIX)
PINS = {
    'source/x64_run.c':'b42098b92464c03e92a35a88de5076867ddffed768a1bc4af03d97288961293c',
    'source/x64_native_fixed_cache.h':'9f071727f32d10eecc0e0ea22f0a54a6bc8587198349b39f3c51add7fe69c157',
    FIX+'/remap.c':'7e1265c44f3f825e3218be715781cf8c890e68278eb389a635b2e5c8bcdaa3e6',
    FIX+'/check.py':'7828094de6445cd1ef047f1164b4d8c3b33c78e9a10bf2b81c81a109944dfe8a',
    'tests/x64_native_fixed_cache_lookahead.c':'2c806fe6703ed923f9e2df4e3ec3df3798aea307e10343a82d27f9e545eb1bab',
}
FIELDS = ('ahead clear_A calls retired native_blocks executed_hits hit_prefix hit_full '
          'full_fetches fetch_ad_commits fetch_ad_retries exec_bytes exec_spans thread_ns').split()


def need(ok, what):
    if not ok:
        raise ValueError(what)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def expected(a, c, n):
    # Warm INC ends at page boundary. An A update requires a full recheck
    # and (for the short probe only) restoration of the original full window.
    spans = [17 if a else 960, 2, 960, 960]
    if c:
        spans += [960]*(1+a)
    return dict(zip(FIELDS[:-1], [a,c,n,4*n,2*n,2*n,(1+a)*n,(1-a)*n,(3-a)*n,
                    c*n,0,sum(spans)*n,(len(spans)+1+c*(1+a))*n]))


def parse(text, ahead, timed):
    rows = text.splitlines()
    if not timed:
        need(rows.count('Canonical low/high remaps, poll changes, NX and one-instruction budget: 20 PASS') == 1
             and rows.count('Mixed four exact budgets PASS') == 1
             and rows.count('SoftFloat ADDSS=3 FLD1+FADD=2 PASS') == 1, 'missing component control')
        rows = [line for line in rows if line.startswith('mixed ')]
    need(len(rows) == 2, 'row count')
    result = []
    for clear, line in enumerate(rows):
        need(re.fullmatch(r'mixed(?: (?:0|[1-9][0-9]*)){14}',line), 'malformed row')
        row = dict(zip(FIELDS, map(int, line.split()[1:])))
        ns = row.pop('thread_ns')
        need((ns > 0) == timed and row == expected(ahead,clear,8192 if timed else 128),
             'counter or timing mismatch')
        result.append(dict(**row, thread_ns=ns))
    return result


def checkout(repo, out, env):
    def git(*args):
        return subprocess.run(['git','-c','core.fsmonitor=false','-C',repo,*args],
            env=dict(env,GIT_ALLOW_PROTOCOL='file',GIT_OPTIONAL_LOCKS='0',GIT_NO_LAZY_FETCH='1',
                     GIT_NO_REPLACE_OBJECTS='1'), stdout=subprocess.PIPE,check=True,timeout=45).stdout
    need(git('rev-parse','--verify',REV+'^{tree}').decode().strip()==TREE,'source tree')
    raw = git('archive','--format=tar',REV,'--',*FILES)
    with tarfile.open(fileobj=io.BytesIO(raw),mode='r:') as tar:
        for obj in tar:
            name = Path(obj.name)
            need(not name.is_absolute() and '..' not in name.parts, 'archive path')
            if obj.isdir():
                continue
            need(obj.isfile() and obj.size < 1024*1024, 'archive entry')
            dst = out/name
            dst.parent.mkdir(parents=True,exist_ok=True)
            with dst.open('xb') as f:
                f.write(tar.extractfile(obj).read())
    for name,pin in PINS.items():
        need(digest((out/name).read_bytes()) == pin, 'changed '+name)
    # Reuse the published compiler configuration, leaving its old revision
    # gate intact. Only the remap fixture's main needs a private new name.
    cfg = {'__file__':str(out/FIX/'check.py'), '__name__':'fixture'}
    exec(compile((out/FIX/'check.py').read_bytes(), 'check.py', 'exec'),cfg)
    source = (out/FIX/'remap.c').read_text()
    need(source.count('int main(void)') == 1, 'fixture entry')
    (out/'remap.inc').write_text(source.replace('int main(void)','static int remap_tests(void)'))
    (out/'mixed.c').write_bytes((HERE/'mixed.c').read_bytes())
    return cfg


def experiment(repo,out,run,syntax,pairs):
    env = dict(PATH='/usr/bin:/bin',LC_ALL='C',TMPDIR=str(out))
    cfg = checkout(repo,out,env)
    cc = cfg['CC']+cfg['CPU']+cfg['CACHE']+cfg['ADAPTER']
    option = cfg['OPTION']
    need(option == '-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1' and
         not any('MEMORY_LOOKAHEAD' in x for x in cc),'option separation')
    report = dict(commit=REV,tree=TREE,fixture_sha256=digest((out/'mixed.c').read_bytes()),
                  core_only=True,executed=False,syntax=False,timed_pairs=0)
    def call(*args,timeout=60,observe=False):
        result = subprocess.run(args,cwd=out,env=env,check=True,timeout=timeout,
                                text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE if observe else None)
        if observe:
            need(re.fullmatch(r'native replay total syncs=[1-9][0-9]*\n',result.stderr),
                 'unexpected backend report')
        return result.stdout
    if syntax or run:
        for extra in ([],[option]):
            call(*cc,*extra,'-fsyntax-only','mixed.c','tests/x64_native_fixed_cache_lookahead.c')
        report['syntax'] = True
    if not run:
        return report
    libs = ['build/aarch64/libskrillex-'+x+'.a' for x in ('x87-softfloat','softfloat')]
    call('make','-s','-j1','-f','tools/build/x86_softfloat.mk','-f','tools/build/x87_softfloat.mk',
         'CXXFLAGS=-O2','BUILD_DIR=build',*libs,timeout=420)
    sources = ['source/'+name+'.c' for name in cfg['CORE'] if name!='x64_run']
    sources.append('tests/x64_native_fixed_cache_arena.c')
    objects = []
    for path in sources:
        name = Path(path).stem+'.o'
        call(*cc,'-c',path,'-o',name,timeout=150)
        objects.append(name)
    qemu = ['qemu-aarch64','-cpu','cortex-a57']
    checked = []
    for a,extra in enumerate(([],[option])):
        call(*cc,*extra,'-c','source/x64_run.c','-o','run.o',timeout=150)
        for src,binary in [('tests/x64_native_fixed_cache_lookahead.c','bounds'),('mixed.c',f'mixed{a}')]:
            call(*cc,*extra,src,'run.o',*objects,*libs,'-static','-pthread',
                 '-Wl,--gc-sections','-Wl,--wrap=skr_machine_ram_span','-o',binary)
        output = call(*qemu,'./bounds',observe=True)
        need('Memory boundary, changed ModR/M, exact span, tighter budget and page edges PASS'
             in output.splitlines() and 'trial=2 native_polls=3 reference_polls=3 retired=2 hits=2 commits=1 retries=1'
             in output.splitlines(),'page-table alias or bounds')
        checked.append(parse(call(*qemu,f'./mixed{a}',observe=True),a,False))
    report.update(executed=True,checked=checked,timed_pairs=pairs,
                  tools=[call(tool,'--version').splitlines()[0] for tool in (cc[0],qemu[0])])
    if pairs:
        observations = []
        for i in range(pairs):
            order = (0,1) if i%2==0 else (1,0)
            rows = {a:parse(call(*qemu,f'./mixed{a}','--timed',observe=True),a,True) for a in order}
            observations.append([[item['thread_ns'] for item in rows[a]] for a in range(2)])
        report.update(order='alternating AB/BA, rows always [off,on] x [A set,A cleared]',
                      timed_raw_ns=observations,retired_per_measurement=32768,
                      median_change_pct=[round(statistics.median(
                          100*(b[c]/a[c]-1) for a,b in observations),3) for c in (0,1)])
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repo',type=Path)
    parser.add_argument('--syntax',action='store_true')
    parser.add_argument('--run',action='store_true')
    parser.add_argument('--pairs',choices=(0,4,8,12),type=int,default=0)
    args = parser.parse_args()
    need(args.run or not args.pairs,'timing requires --run')
    os.nice(19-os.nice(0))
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    for key,cap in ((resource.RLIMIT_CORE,0),(resource.RLIMIT_CPU,120),
                    (resource.RLIMIT_AS,768*1024**2),(resource.RLIMIT_FSIZE,32*1024**2)):
        cap = min(x for x in (cap,*resource.getrlimit(key)) if x!=resource.RLIM_INFINITY)
        resource.setrlimit(key,(cap,cap))
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        result = experiment(args.repo.resolve(strict=True),Path(tmp),args.run,args.syntax,args.pairs)
    print(json.dumps(result,indent=2))


if __name__ == '__main__':
    main()
