#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fixed drained-queue checkpoint on a stopped synthetic machine."""
import argparse
from hashlib import sha256
import importlib.util
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

HERE=Path(__file__).resolve().parent
BASE='p1-cpu-virtio-gpu-restore-20261221'
IRQ='p1-cpu-virtio-gpu-irq9-20261221'
CUT_HASH='f7bb7eb877feee4c66386ce25ef526d4e0e75a7d6674fd4997109516b78725c8'
DQ=2098388+4096
GPU=DQ+440
GQ=GPU+131072
PROOF=GQ+440
SIZE=PROOF+480
POINTS=(121,126,127,131,132,134,135,136,146)
RIPS={121:0x10302,126:0x10339,127:0x10344,131:0x1200e,132:0x12015,
      134:0x12019,135:0x1201b,136:0x10346,146:0x10380}


def check(ok,why):
    if not ok:
        raise ValueError(why)


def sha(data):
    return sha256(data).hexdigest()


def build(root,tmp,sanitize):
    sys.dont_write_bytecode=True
    ev=root/'docs/evidence'
    parent=ev/BASE
    path=parent/'run.py'
    check(sha(path.read_bytes())=='72e66f7356b25b2b030c8057ab20884810f0419ad757bd03bc8239c8be0a8c5e','builder')
    spec=importlib.util.spec_from_file_location('fixture',path)
    f=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(f)
    edit=f.edit
    joint=f.read(parent/'joint.c','1dcf13f8d4560143bb9742a9f225e5e426f11d2c3f0fe30b40b3c11705b7fd90')
    gpu=f.read(parent/'gpu.c','294bdf4c3af166c3f69fe5281e8274a1237fc3ba96b2d9f5c59786fa771059c3')
    header=f.read(parent/'join.h','99e5ad815c378c2c7b8e3956dcbfd8fa7bbe882cc9826e90731911d7d31f6f9c')
    guest=f.read(ev/IRQ/'guest.inc','4a5d4a89b7fe0ff06e06ee0c32d46280d85310e0f18ea25149c777aeaca63c44')
    queue=f.read(ev/IRQ/'queues.h','f794028788dfc39a014e3c72535a0be3cb6cc177e9afe503792cf8678918908e')
    joint=edit(joint,'int main(int argc,','int old_driver(int argc,')
    (tmp/'joint.c').write_text(joint+'\n#include "continuation.inc"\n')
    (tmp/'gpu.c').write_text(gpu+'\n#include "gpu.inc"\n')
    (tmp/'join.h').write_text(header)
    (tmp/'guest.inc').write_text(guest.split('/* One-way record')[0].replace('#include "queues.h"',''))
    (tmp/'queues.h').write_text(queue)
    (tmp/'seal.h').write_text('#define CUT_HASH "'+CUT_HASH+'"\n')
    (tmp/'continuation.inc').write_bytes((HERE/'cpu.inc').read_bytes())
    for name in ('gpu.inc','record.h'):
        (tmp/name).write_bytes((HERE/name).read_bytes())
    fixture=f.fixtures

    def prepare(root,tmp):
        sources=fixture(root,tmp)
        path=tmp/'negotiation.inc'
        src=path.read_text()
        # The old policy and its callers remain unchanged. Bind a second,
        # exact post-IRQ policy to the same hardware and ownership checks.
        admission=src[src.index('static int ready_to_save('):src.index('/* LE byte image')]
        for old,new in (
            ('ready_to_save(', 'after_ready('),
            ('stage>LAST || a->invalid','stage!=LAST || a->invalid!=1'),
            ("t->n!=1 || t->irq[0]!='0' || t->irq[1]",'t->n!=(restored?1u:3u)'),
            ('m->queue_selector ||','m->queue_selector!=1 ||'),
            ('m->status!=p.status','m->status!=15'),
            ('!counters(d,0)','!exact_stats(d,1)'),
            ('if (q->ready ||','if (i<2) { if (!drained(m,i)) return 0; continue; }\n        if (q->ready ||')):
            admission=edit(admission,old,new)
        (tmp/'admission.inc').write_text(admission)
        src=edit(src,'static void record_access(',
                 'static void after_access(int,unsigned,uint64_t,const uint8_t *,size_t);\nstatic void record_access(')
        src=edit(src,'    if (!ok || width!=4',
                 '    if (a->count==STEPS) after_access(ok,write,off,p,width);\n    if (!ok || width!=4')
        path.write_text(src)
        return sources

    f.HERE=tmp
    f.fixtures=prepare
    return f.build(root,tmp,sanitize)


def run(exe,mode,n,data=b'',reject=False):
    p=subprocess.run([exe,mode,str(n)],cwd=exe.parent,input=data,capture_output=True,timeout=20)
    if reject:
        check((p.returncode,p.stdout,p.stderr)==(2,b'',b'rejected\n'),'invalid input')
        return
    check((p.returncode,p.stderr,len(p.stdout))==(0,b'',SIZE),
          (mode,n,p.returncode,len(p.stdout),p.stderr[:480]))
    return p.stdout


def report(raw,n,resume):
    check(len(raw)==SIZE and raw[PROOF:PROOF+8]==b'IRQ9D001','observation')
    check(struct.unpack_from('<Q',raw,PROOF+8)==(10,),'epoch')
    check(struct.unpack_from('<QQI',raw,56)==(1+(resume and n>121),n,n%8),'accounting')
    rip=struct.unpack_from('<Q',raw,209)[0]
    check(rip==RIPS[n],'RIP')
    key=bytes((0xdb,8,7))+bytes(5)
    check(raw[:1236].count(key)==1,'PIC binding')
    pic=raw.index(key)-2
    master,slave=raw[pic+1],raw[pic+11]
    level,elcr,accepted=struct.unpack_from('<HHQ',raw,pic+20)
    irq=int(127<=n<132)
    check((master,slave,level,elcr,accepted)==(4*(131<=n<135),2*(131<=n<134),
                                               512*irq,512,3+(n>=131)),'PIC')
    check(not raw[pic] and raw[pic+10]==2*(n==127),'pending request')
    check(struct.unpack_from('<7I',raw,1236+0x20000)==(2,0x5ca11ab1,1,0,0x1101,1280,720),'display')
    if n==146:
        check(struct.unpack_from('<4I',raw,1236+0x2001c)==(0x1102,2,2,16),'capset result')
    completed=1+(n>=127)
    check(struct.unpack_from('<7Q',raw,PROOF+48)==(completed,0,0,0,0,0,3),'GPU counters')
    transitions=b'010'+(b'' if completed==1 else b'1' if irq else b'10')
    check(raw[PROOF+104:PROOF+109]==transitions.ljust(5,b'\0'),'IRQ9 sequence')
    transcript=list(struct.iter_unpack('<BHI',raw[PROOF+109:]))
    history=[(1,0x50,0),(0,0x60,1),(1,0x64,1)]
    check(transcript[46:50]==history+[(0,0x60,0)],'prior completion')
    tail=int(n>=127)+int(n>=131)+int(n>=132)
    check(transcript[50:]==history[:tail]+[(0,0,0)]*(3-tail),'later operations')
    for pos,cursors,signal in ((DQ,[2],0),(GQ,[completed,0],irq)):
        q=struct.unpack_from('<55Q',raw,pos)
        check(q[4:6]==(15,signal) and not any(q[7+6*len(cursors):]),'transport')
        for i,cursor in enumerate(cursors):
            j=7+6*i
            check(q[j+3:j+6]==(8,1,cursor),'ring bookkeeping')
    for pos,value in ((GPU-440-4096+0x102,2),(GPU-440-4096+0x182,2),
                      (GPU+0x202,1+(n>=126)),(GPU+0x402,completed),
                      (GPU+0x1202,0),(GPU+0x1402,0)):
        check(struct.unpack_from('<H',raw,pos)==(value,),'DMA index')
    check(struct.unpack_from('<IIII',raw,GPU+0x404)==(0,408,0,40*(completed==2)),'used entries')
    return f'rip={rip:#x} commands={completed} irq9={irq} accepts={accepted} isr={master}/{slave}'


def verify(exe):
    print(f'bytes={SIZE} history_bytes={SIZE-PROOF} old_gpu_refused=1 old_disk_refused=1')
    for n in POINTS:
        d=run(exe,'direct',n)
        check(d==run(exe,'oracle',n),'oracle')
        if n==121:
            image=d
            check(sha(image)==CUT_HASH,'cut digest')
        if n==126:
            pending=d
        fresh=run(exe,'resume',n,image)
        check(fresh==(d if n==121 else d[:56]+b'\x02'+d[57:]),'resumed')
        state=report(d,n,False)
        check(state==report(fresh,n,True),'record')
        print(f'retired={n} {state} direct={sha(d)} resumed={sha(fresh)}')
    check(image[GQ:]==pending[GQ:] and image[GPU:GQ]!=pending[GPU:GQ],
          'published but unnotified descriptors must be detected in RAM')
    bad=[b'',image[:-1],image+b'X',d,fresh,pending,image[:PROOF],image[:GPU]+pending[GPU:],
         image[:GQ]+d[GQ:]]
    for pos in (56,64,72,209,1236+0x10302,1236+0x12000,1236+0x72018,DQ-4096+0x102,
                DQ+12*8,GPU+0x202,GPU+0x402,GPU+0x1402,GPU+0xa020,GQ+5*8,GQ+12*8,
                GQ+18*8,PROOF,PROOF+8,PROOF+16,PROOF+48,PROOF+96,PROOF+104,
                PROOF+109,PROOF+109+46*7,SIZE-1):
        changed=bytearray(image)
        changed[pos]^=1
        bad.append(changed)
    check(len(set(map(sha,bad)))==len(bad) and image not in bad,'negative control inventory')
    for payload in bad:
        run(exe,'resume',146,payload,reject=True)
    print(f'roundtrip=1 later_pairs=8 calls=1,2 difference=56 image_refusals={len(bad)} '
          'state_refusals=17 pending=RETRY fresh_disk_reads=0 fresh_notify=1 '
          'GET_CAPSET_INFO=2,2,16 irq9_total=2 halted=1 PASS')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',required=True,type=Path)
    parser.add_argument('--ubsan',action='store_true')
    args=parser.parse_args()
    check(len(os.sched_getaffinity(0))==1 and os.getpriority(os.PRIO_PROCESS,0)==19,
          'use nice -n 19 taskset -c ONE_CPU')
    with tempfile.TemporaryDirectory(dir=HERE) as name:
        verify(build(args.root.resolve(strict=True),Path(name),args.ubsan))
