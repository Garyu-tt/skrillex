#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One-CPU offline synthetic test. No physical target or boot inputs."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import resource
import subprocess
import tarfile
import tempfile

HERE=Path(__file__).resolve().parent
REV='c84b347c01184a3dbbba8d80ca5927938fd53df8'
TREE='4d8f8d3e77996feb57293fb7e82d51b2f4163dee'
PATCHED='3120873f8a0dbf55e8381a0450adc4216c327410fab3cdbf55d4202252262fbd'
ORIGINAL='b42098b92464c03e92a35a88de5076867ddffed768a1bc4af03d97288961293c'
EMITTER='cbc2a4144418c70833f876d34bd10e8608e79a99215da23c00c8c35a02e81a27'
DENSE='f4af67d6cd9e2ceb315183a2d045866b2c3fab64b47c955c49fc4d00c3d615db'
CORE='usir block_cache x64_lift machine x64_mmu x64_lapic x64_interrupt x64_syscall x64_cpuid aarch64_emit native_code'.split()
FIXTURES='x64_native_fixed_cache_config.h x64_native_fixed_cache_prefix.c x64_native_fixed_cache_arena.c x64_paged_regression.c'.split()
CC='aarch64-linux-gnu-gcc'
FLAG='-DSKR_X64_FIXED_CACHE_KEEP_OVERFLOW_VICTIM=1'
FLAGS='''-Iinclude -Isource -Itests -O2 -UNDEBUG -std=c11 -Wall -Wextra -Wpedantic -Werror
-D_GNU_SOURCE -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_FIXED_CACHE
-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_DENSE=1 -DSKR_X64_SYSTEM_CANONICAL_PAIR
-include tests/x64_native_fixed_cache_config.h -mcpu=cortex-a57 -mno-outline-atomics
-mgeneral-regs-only -mstrict-align -ffreestanding -fno-builtin -ffunction-sections -fdata-sections'''.split()
WRAPS='skr_machine_ram_span skr_aarch64_emit_machine skr_native_code_execute_machine skr_x64_native_borrowed_test_sync'.split()


def need(cond,msg):
    if not cond:
        raise ValueError(msg)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def command(argv,root,expected=0,timeout=90,stdin=b''):
    env=dict(PATH='/usr/bin:/bin',LC_ALL='C',TMPDIR=str(root),
             GIT_NO_LAZY_FETCH='1',GIT_OPTIONAL_LOCKS='0',GIT_ALLOW_PROTOCOL='file')
    res=subprocess.run(argv,cwd=root,env=env,input=stdin,capture_output=True,timeout=timeout)
    if res.returncode!=expected:
        raise RuntimeError(f'{argv[0]} rc={res.returncode} {res.stderr[-2500:].decode(errors="replace")}')
    return res.stdout,res.stderr


def sources(repo,root):
    git=['git','-C',repo]
    need(command([*git,'rev-parse',REV+'^{tree}'],root)[0].decode().strip()==TREE,'source commit')
    files=['source/'+k+'.c' for k in CORE+['x64_run']]+['tests/'+k for k in FIXTURES]
    archived=command([*git,'archive','--format=tar',REV,*files,'source/*.h','include/skrillex/*.h'],root)[0]
    need(0<len(archived)<8*1024**2,'archive bound')
    seals={}
    with tarfile.open(fileobj=io.BytesIO(archived),mode='r:') as tar:
        for entry in tar:
            if entry.isdir():
                continue
            name=entry.name
            need(entry.isfile() and '..' not in Path(name).parts and
                 (name in files or (name.startswith(('source/','include/skrillex/')) and name.endswith('.h'))),
                 'source path')
            target=root/name
            target.parent.mkdir(exist_ok=True,parents=True)
            data=tar.extractfile(entry).read()
            with target.open('xb') as f:
                f.write(data)
            seals[name]=sha(data)
    for name,pin in [('aarch64_emit.c',EMITTER),('x64_native_fixed_cache_dense.h',DENSE),('x64_run.c',ORIGINAL)]:
        need(seals['source/'+name]==pin,name)
    return sha(json.dumps(seals,sort_keys=True).encode())


def build(root):
    run='source/x64_run.c'
    cmd=[CC,*FLAGS,'-c']
    command([*cmd,run,'-o','stock.o'],root)
    command(['patch','--batch','--fuzz=0','-p1'],root,stdin=(HERE/'keep.patch').read_bytes())
    need(sha((root/run).read_bytes())==PATCHED,'patched bytes')
    command([*cmd,run,'-o','off.o'],root)
    need((root/'stock.o').read_bytes()==(root/'off.o').read_bytes(),'default object changed')
    command([*cmd,FLAG,run,'-o','keep.o'],root)
    for bad in ([FLAG,'-USKR_X64_FIXED_CACHE_DENSE'],[FLAG[:-1]+'0']):
        out,err=command([CC,*FLAGS,*bad,'-fsyntax-only',run],root,1)
        need(b'keeping the old victim requires a dense fixed cache' in err,'macro guard')
    common=['source/'+k+'.c' for k in CORE]+['tests/x64_native_fixed_cache_arena.c']
    for src in common:
        command([*cmd,src],root)
    return [Path(path).stem+'.o' for path in common]


def run(root,objects):
    result={}
    for mode in ('stock','keep'):
        cmd=[CC,*FLAGS,*([] if mode=='stock' else [FLAG]),'-static','-Wl,--gc-sections']
        cmd += ['-Wl,--wrap='+name for name in WRAPS]
        command([*cmd,HERE/'probe.c',mode+'.o',*objects,'-o',mode],root)
        out,err=command(['qemu-aarch64','-cpu','cortex-a57','./'+mode],root,timeout=15)
        result[mode]=json.loads(out)
        need(err==f'native replay total syncs={result[mode]["sync_total"]}\n'.encode(),'adapter totals')
    a,b=result.values()
    need(a['reused']['hits']<b['reused']['hits'] and a['reused']['retired']==b['reused']['retired'],'reuse')
    need(a['reused']['overflow_retries']==b['reused']['overflow_retries'],'equal overflow load')
    need(a['cold']['hits']==b['cold']['hits'] and a['cold']['emits']==b['cold']['emits'],'negative control')
    for key in ('victim_bytes','reserve_bytes','refusals','semantics_controls'):
        need(a[key]==b[key],key)
    for name in ('old','overflow','new'):
        stock=(root/('stock-'+name)).read_bytes()
        keep=(root/('keep-'+name)).read_bytes()
        need(stock==keep,'machine bytes')
        result[name+'_code']=dict(bytes=len(stock),sha256=sha(stock))
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repository',type=Path)
    args=parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    os.nice(19-os.nice(0))
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        root=Path(tmp)
        inputs=sources(args.repository.resolve(strict=True),root)
        objects=build(root)
        result=run(root,objects)
        result.update(commit=REV,tree=TREE,sources_sha256=inputs,patch_sha256=sha((HERE/'keep.patch').read_bytes()),
                      fixture_sha256=sha((HERE/'probe.c').read_bytes()),flags=FLAGS,option=FLAG,
                      compiler=command([CC,'--version'],root)[0].decode().splitlines()[0],
                      qemu=command(['qemu-aarch64','--version'],root)[0].decode().splitlines()[0],
                      disabled_object_sha256=sha((root/'off.o').read_bytes()),disabled_same_as_stock=True,
                      physical_execution=False,guest_os_booted=False,timing=False)
        print(json.dumps(result,indent=2,sort_keys=True))


if __name__=='__main__':
    main()
