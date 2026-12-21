#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Only public decoder sources and synthetic in-memory inputs."""
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess as sp
import sys
import tempfile
from segment import adapter, require, segment

HERE=Path(__file__).resolve().parent
FLAGS='''-std=c11 -O2 -Wall -Wextra -Werror -D_GNU_SOURCE -DSKR_DIAGNOSTIC_TRACK_OS_XMM
-DSKR_DIAGNOSTIC_PROBE_AMD64_V1 -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED
-DSKR_DIAGNOSTIC_X87_SOFTFLOAT -DSKR_X64_FIXED_CACHE_2WAY -DSKR_X64_FIXED_CACHE_DENSE'''.split()


def build(src,tmp):
    m=(HERE/'sources.sha256').read_bytes()
    for line in m.decode('ascii').splitlines():
        digest,name=line.split()
        require(sha256((src/name).read_bytes()).hexdigest()==digest,name)
    print('sources_sha256='+sha256(m).hexdigest())
    cmd=['gcc',*FLAGS,'-I'+str(src/'source'),'-I'+str(src/'include')]
    env=dict(PATH='/usr/bin:/bin',TMPDIR=str(tmp),LC_ALL='C')
    files=[HERE/'adapter.c',src/'source/x64_lift.c',src/'source/usir.c']
    sp.run(cmd+['-fPIC','-shared',*files,'-o','libseg.so'],cwd=tmp,env=env,check=True,timeout=90)
    probe=src/'docs/evidence/p1-native18-xmessage-20261221/system.c'
    sp.run(cmd+[probe,'-L.','-lseg','-Wl,-rpath,$ORIGIN','-o','old_check'],cwd=tmp,env=env,check=True,timeout=30)
    return adapter(tmp/'libseg.so')


def verify(src,tmp):
    decode=build(src,tmp)
    imul=bytes.fromhex('66 41 0f af 14 04')
    body=b'\x90'+imul+bytes.fromhex('83 c0 01 75 f4')
    loop=[(0x4000,body)]*2+[(0x400c,b'\xeb\xfe')]
    page=[(0x4ffe,b'\x90\x90'),(0x5000,b'\x90\x75\xfb')]
    a=(0xb000,b'\x90\x75\xfd')
    b=(0xb003,b'\x90\x90\xeb\xf9')
    x,y=[a,a,b,a],[a,b,a,a]
    require(sorted(x)==sorted(y),'histogram')
    cases=[
        ('memory-loop',loop,[0x4000,0x4001,0x4007]*2+[0x400c],{}),
        ('readable-pages',page,[0x4ffe],{}),
        ('budget-two',page,[0x4ffe,0x5000],dict(quantum=2)),
        ('initial-shadow',page,[0x4ffe,0x4fff],dict(shadow=True)),
        ('system',[(0x6000,bytes.fromhex('90 0f ae e8 90 c3'))],[0x6000,0x6001,0x6004,0x6005],{}),
        ('limit',[(0x7000,b'\x90'*66+b'\xeb\xfe')],[0x7000,0x7040],{}),
        ('crossing-imul',[(0x8ffd,imul)],[0x8ffd],{}),
        ('rep-entry',[(0xa000,b'\xf3\xa4')],[0xa000],{}),
        ('order-AABA',x,[0xb000,0xb000,0xb003,0xb000,0xb001],dict(quantum=4)),
        ('order-ABAA',y,[0xb000,0xb003,0xb005,0xb000,0xb000,0xb001],dict(quantum=4))]
    for name,tbs,want,opts in cases:
        stream=b''.join(struct.pack('<QQ',pc,len(t))+t for pc,t in tbs)
        probe=sp.run([tmp/'old_check'],input=stream,capture_output=True,check=True,timeout=5)
        rows=[list(map(int,r.split())) for r in probe.stdout.splitlines()]
        require(len(rows)==len(tbs) and not probe.stderr,'coverage')
        require(all(used==len(t) and count>0 and not fail
                    for (used,count,fail),(_,t) in zip(rows,tbs)),'positions')
        pred=segment(decode,tbs,**opts)
        require([r.pc for r in pred]==want,name+' starts')
        require(sum(x[1] for x in rows)==sum(r.count for r in pred),name+' count')
        if name=='memory-loop':
            require([r.end for r in pred[:3]]==['before-memory','memory','jcc'],'memory split')
            require(pred[1].width==2 and pred[1].used==6,'word IMUL')
        if name=='system':
            require([r.end for r in pred]==['prefix','sys-lfence','prefix','sys-ret'],'system split')
        if name=='rep-entry':
            require(pred[0].end=='sys-rep','REP')
        pcs=','.join(f'{pc:x}' for pc,t in tbs)
        path=','.join(f'{r.pc:x}/{r.end}/{r.count}' for r in pred)
        print(f'{name} input={pcs} candidate={path}')
    errors=[
        ('changed bytes',[(0x11,b'\xeb\xfe'),(0x11,b'\x90')]),
        ('edge',[(0x11,b'\xeb\xfe'),(0x15,b'\xc3')]),
        ('edge',[(0x11,b'\x90'),(0x15,b'\xc3')]),
        ('unknown tail',[(0x11,b'\x90')]),
        ('partial',[(0x8ffd,imul[:3])]),
        ('internal edge',[(0x11,b'\xeb\xfe\x90')]),
        ('unmodeled successor',[(0x11,b'\xc3'),(0x19,b'\x90')]),
        ('bounds',[(0x11,b'')])]
    for expect,tbs in errors:
        try:
            segment(decode,tbs)
        except ValueError as exc:
            require(str(exc)==expect,(expect,str(exc)))
        else:
            raise ValueError('accepted '+expect)
    print(f'cases={len(cases)} refused={len(errors)} synthetic_only=1 guest_execution=0 PASS')


if __name__=='__main__':
    require(len(sys.argv)==2 and os.getpriority(os.PRIO_PROCESS,0)==19 and
            len(os.sched_getaffinity(0))==1,'nice -n 19 taskset -c ONE_CPU python3 -B run.py SKR')
    with tempfile.TemporaryDirectory(dir=HERE) as name:
        verify(Path(sys.argv[1]).resolve(strict=True),Path(name))
