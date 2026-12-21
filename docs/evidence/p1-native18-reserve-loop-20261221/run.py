#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One CPU, hosted Cortex-A57 fixture. No source tree writes or guest images."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import resource
import subprocess
import tempfile

HERE=Path(__file__).resolve().parent
CC='aarch64-linux-gnu-gcc'
OPTIONS='''-std=c11 -O1 -Wall -Wextra -Wpedantic -Werror -UNDEBUG
-Iinclude -Isource -Itests -D_GNU_SOURCE -DSKR_DIAGNOSTIC_TRACK_OS_XMM
-DSKR_X64_SYSTEM_CANONICAL_PAIR -DSKR_X64_FIXED_CACHE_DENSE=1 -DSKR_X64_FIXED_CACHE_2WAY=1
-include tests/x64_native_fixed_cache_config.h -mcpu=cortex-a57 -mno-outline-atomics
-mgeneral-regs-only -mstrict-align -ffreestanding -fno-builtin -ffunction-sections -fdata-sections'''.split()
FLAG='-DSKR_X64_FIXED_CACHE_OVERFLOW_LOOP=1'
CORE='usir block_cache x64_lift machine x64_mmu x64_lapic x64_interrupt x64_syscall x64_cpuid aarch64_emit native_code'.split()
FIXTURES='x64_native_fixed_cache_config.h x64_native_fixed_cache_prefix.c x64_native_fixed_cache_arena.c x64_paged_regression.c'.split()
WRAPS='skr_machine_ram_span skr_aarch64_emit_machine skr_native_code_execute_machine skr_native_code_execute_fixed_hit skr_x64_native_borrowed_test_sync skr_x64_lift_system_block'.split()
STOCK='b42098b92464c03e92a35a88de5076867ddffed768a1bc4af03d97288961293c'
PATCHED='bbcb39ea2057676859192850fb107be619b160f59fedd0641bdf38d60e52e25c'
INPUTS='b5623a0bae61a9aae7443c232c418307d74d5c61f0896b8fadff77b1956441ab'


def sha(data):
    return sha256(data).hexdigest()


def need(cond,reason):
    if not cond:
        raise ValueError(reason)


def command(root,*argv,refuse=False):
    p=subprocess.run(argv,cwd=root,env=dict(PATH='/usr/bin:/bin',LC_ALL='C',TMPDIR=str(root)),
                     capture_output=True,input=b'',timeout=100)
    if refuse:
        need(p.returncode and b'overflow loop experiment requires dense cache without v2 diagnostics' in p.stderr,'guard')
    elif p.returncode:
        raise RuntimeError(p.stderr.decode(errors='replace')[-1600:])
    return p.stdout,p.stderr


def inputs(root,dest=None):
    files=['source/'+k+'.c' for k in CORE+['x64_run']]+['tests/'+k for k in FIXTURES]
    for folder in ('source','include/skrillex'):
        files+=sorted(f.relative_to(root).as_posix() for f in (root/folder).glob('*.h'))
    seals={}
    for name in files:
        p=root/name
        need(p.is_file() and not p.is_symlink() and p.stat().st_size<4*1024**2,'file bound')
        data=p.read_bytes()
        seals[name]=sha(data)
        if dest:
            path=dest/name
            path.parent.mkdir(parents=True,exist_ok=True)
            with path.open('xb') as f:
                f.write(data)
    need(seals['source/x64_run.c']==STOCK,'runner changed')
    return sha(json.dumps(seals,sort_keys=True).encode())


def build(root,repo):
    need(inputs(repo,root)==INPUTS,'source set changed')
    runner='source/x64_run.c'
    cmd=[CC,*OPTIONS,'-fstack-usage','-c']
    command(root,*cmd,runner,'-o','stock.o')
    command(root,'patch','--batch','--fuzz=0','-p1','-i',HERE/'loop.patch')
    need(sha((root/runner).read_bytes())==PATCHED,'patch')
    command(root,*cmd,runner,'-o','off.o')
    need((root/'stock.o').read_bytes()==(root/'off.o').read_bytes(),'default object')
    command(root,*cmd,FLAG,runner,'-o','loop.o')
    for bad in ([FLAG,'-USKR_X64_FIXED_CACHE_DENSE'],[FLAG[:-1]+'0'],[FLAG,'-DSKR_DIAGNOSTIC_FIXED_CACHE'],
                [FLAG,'-USKR_X64_FIXED_CACHE_2WAY','-DSKR_X64_FIXED_CACHE_4WAY']):
        command(root,CC,*OPTIONS,*bad,'-fsyntax-only',runner,refuse=True)
    for src in ['source/'+k+'.c' for k in CORE]+['tests/x64_native_fixed_cache_arena.c']:
        command(root,*cmd,src)


def check(d):
    expected=dict(self=31,exact=30,condition=31,alternate=0,small=0,lfence=0,mfence=0,
                  change=30,tail=30,clear_a=31,remap=30,nx=0,unmap=0,cross=0,migrate=31,
                  reenter=62,partial=31)
    for mode in ('stock','loop'):
        part=d[mode]
        need(set(part)==set(expected)|{'total_syncs','metadata_bytes'},'case inventory')
        need(sum(part[k]['syncs'] for k in expected)==part['total_syncs'],'sync sum')
    for key,hits in expected.items():
        a,b=d['stock'][key],d['loop'][key]
        need(a['overflow_hits']==0 and b['overflow_hits']==hits,key+' eligibility')
        need(bool(hits) or a==b,key+' negative control')
        need(all(a[k]==b[k] for k in ('retired','polls','fetch')),key+' work')
        need(b['hits']-a['hits']==hits,key+' hits')
        need(all(a[k]-b[k]==hits for k in ('emits','lifts','oversized')),key+' translation')
        need(a['emitter_calls']-b['emitter_calls']==2*hits,key+' retry')
        skipped=0 if key=='migrate' else hits
        need(a['syncs']-b['syncs']==skipped,key+' sync count')
        need(a['sync_bytes']-b['sync_bytes']==skipped*(5392 if key=='condition' else 4952),
             key+' sync payload')


def audit(root,name):
    stack=[int(line.split('\t')[1]) for line in (root/(name+'.su')).read_text().splitlines()
           if ':run_code' in line]
    need(len(stack)==1,'run_code stack')
    def asm(symbol):
        blob,_=command(root,'aarch64-linux-gnu-objdump','-d','--disassemble='+symbol,name)
        return ' '.join(blob.decode().split())
    fixed=asm('skr_native_code_execute_fixed_hit')
    need(all(x in fixed for x in ('isb','<validate_code>','<bare_metal_span_valid>',
                                    '<skr_native_code_execute_machine>')),'fixed-hit path')
    sync=asm('__aarch64_sync_cache_range')
    need(all(x in sync for x in ('ic ivau','dc cvau','dsb ish','isb')),'sync helper')
    return {'object_sha256':sha((root/(name+'.o')).read_bytes()),'run_code_frame':stack[0]}


def exercise(root):
    objects=[k+'.o' for k in CORE]+['x64_native_fixed_cache_arena.o']
    out={}
    for name in ('stock','loop'):
        flags=[] if name=='stock' else [FLAG]
        command(root,CC,*OPTIONS,*flags,'-static','-Wl,--gc-sections',*['-Wl,--wrap='+n for n in WRAPS],
                HERE/'probe.c',name+'.o',*objects,'-o',name)
        stdout,err=command(root,'qemu-aarch64','-cpu','cortex-a57','./'+name)
        record=json.loads(stdout)
        need(err==f'native replay total syncs={record["total_syncs"]}\n'.encode(),'adapter totals')
        out[name]=record
    check(out)
    out['build']={'source_set_sha256':INPUTS,'stock_sha256':STOCK,'patched_sha256':PATCHED,
                  'off_equals_stock':(root/'stock.o').read_bytes()==(root/'off.o').read_bytes(),
                  'compiler':command(root,CC,'--version')[0].decode().splitlines()[0],
                  'qemu':command(root,'qemu-aarch64','--version')[0].decode().splitlines()[0],
                  **{n:audit(root,n) for n in ('stock','loop')}}
    return out


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repository',type=Path)
    args=parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE,(0,0))
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    os.nice(19-os.nice(0))
    with tempfile.TemporaryDirectory(dir=HERE) as name:
        root=Path(name)
        build(root,args.repository.resolve(strict=True))
        print(json.dumps(exercise(root),indent=2,sort_keys=True))
