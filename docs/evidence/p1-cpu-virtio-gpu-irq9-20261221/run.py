#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Single-core local CPU, disk and GPU witness in a temporary directory."""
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
SEALS={
    8:'1e08b9e2f38d0eae23f34d29bae636827ed046a22dd0b0688197cbb504f7ef0a',
    18:'245ad013c3146f369dadb58a6b4237dc89e18f16ef74b040d2beb27c893e8149',
    22:'3b3695dc7f8d4f0b5582413bb60d5d7ffe3575e88b7ebd7a3e48603d4a0e7920',
    27:'c8c3e8f853c0942879da0625aab846c519eb8b2d8c9e56bcdb54626297b4aad7',
}
RAM=2098388
DISK=4096
GPU=131072
QUEUE=440
OBS=RAM+DISK+GPU+2*QUEUE
SIZE=2234013
CUTS={8:(23,0x10086),18:(33,0x100e4),22:(37,0x1010c),27:(42,0x1012f)}
TARGET={
    103:(0x102c7,'a58e3d1132e6fd24a1778587c00d95d830fc7d1d11212263f13119d53cb3df35'),
    107:(0x1200e,'9c415d9c81c23eb809494d77089d2f7b736d84682a29437476ec2cb1937764b0'),
    108:(0x12015,'15edd7c68b014243840a5fac3727f4bc96cf09a35adba0bf86a76a0f772f2fa9'),
    110:(0x12019,'2b514e7c415ee2cec6bc854632486354b9b190dd3edaa94c61709052a1e1332f'),
    111:(0x1201b,'d9032e6cd6e2e4e1b9d4483d6a32eb2da0784acc1591bee09aff43d489305253'),
    112:(0x102c9,'4ab9d471b8e3cc19fff3b4e340e2f2375ef7e16151a357d316f3be37c81303d1'),
    122:(0x10303,'27e40d57411099ebdfaad5e50ec9e2887104857affa4519b4e68b45ae6bcd5a0'),
}


def check(ok,why):
    if not ok:
        raise ValueError(why)


def sha(data):
    return sha256(data).hexdigest()


def build(root,tmp,sanitize):
    sys.dont_write_bytecode=True
    parent=root/'docs/evidence'/BASE
    path=parent/'run.py'
    check(sha(path.read_bytes())=='72e66f7356b25b2b030c8057ab20884810f0419ad757bd03bc8239c8be0a8c5e','builder')
    spec=importlib.util.spec_from_file_location('fixture',path)
    f=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(f)
    edit=f.edit
    joint=f.read(parent/'joint.c','1dcf13f8d4560143bb9742a9f225e5e426f11d2c3f0fe30b40b3c11705b7fd90')
    gpu=f.read(parent/'gpu.c','294bdf4c3af166c3f69fe5281e8274a1237fc3ba96b2d9f5c59786fa771059c3')
    header=f.read(parent/'join.h','99e5ad815c378c2c7b8e3956dcbfd8fa7bbe882cc9826e90731911d7d31f6f9c')
    for step,digest in SEALS.items():
        anchor='{'+str(step)+',"'
        old=joint.split(anchor)[1][:64]
        check(len(digest)==64 and len(bytes.fromhex(digest))==32,'seal')
        joint=edit(joint,old,digest)
    joint=edit(joint,'CHECK(argc==3);','CHECK(argc==4); unsigned goal=(unsigned)atoi(argv[3]);')
    joint=edit(joint,'static void check_cpu(','#include "guest.inc"\nstatic void check_cpu(')
    joint=edit(joint,'!memcmp(s->ram+ENTRY,program_bytes,length)',
               'length==360 && program_bytes[359]==0xf4 && !memcmp(s->ram+ENTRY,program_bytes,359) && '
               '!memcmp(s->ram+ENTRY+359,driver,sizeof driver) && !memcmp(s->ram+CONTINUE_PC,finish,sizeof finish) && '
               '!memcmp(s->ram+HAND9,service,sizeof service)')
    joint=edit(joint,'Wire w={.p=malloc(IMAGE_SIZE+1)', 'Wire w={.p=malloc(OBS_BYTES+1)')
    joint=edit(joint,'code(j.s.ram+ENTRY,steps,&boundary);',
               'code(j.s.ram+ENTRY,steps,&boundary);\n        append_driver(&j.s);')
    joint=edit(joint,'    if (ref) oracle(&j.s,done?LIMIT:15+steps);',
               '    CHECK(done==(goal!=0));\n'
               '    unsigned budget=goal==LAST_N?LIMIT:goal;\n'
               '    if (ref) oracle(&j.s,done?budget:15+steps);')
    joint=edit(joint,'else execute(&j.s,done?LIMIT:15+steps);',
               'else execute(&j.s,done?budget:15+steps);')
    joint=edit(joint,'    check_cpu(&j,steps,done,load);',
               '    if (done) observe(&j,&w,goal,load);\n'
               '    else {\n        check_cpu(&j,steps,done,load);')
    joint=edit(joint,'    close_graphics(&j.s.machine,done);','    }\n    close_graphics(&j.s.machine,0);')
    joint=edit(joint,'1,IMAGE_SIZE,stdout)==IMAGE_SIZE','1,w.n,stdout)==w.n')
    marker='/* After the final comparison point only.'
    check(gpu.count(marker)==1 and OBS>SIZE,'GPU postcheck')
    (tmp/'gpu.c').write_text(gpu.split(marker)[0]+'#include "observe.inc"\n')
    (tmp/'joint.c').write_text(joint)
    (tmp/'join.h').write_text(header)
    for name in ('queues.h','guest.inc','observe.inc'):
        (tmp/name).write_bytes((HERE/name).read_bytes())
    f.HERE=tmp
    return f.build(root,tmp,sanitize)


def run(exe,mode,cut,n,data=b'',reject=False):
    p=subprocess.run([exe,mode,str(cut),str(n)],cwd=exe.parent,input=data,capture_output=True,timeout=20)
    if reject:
        msg=b'unaddressable retired=14 status=11\n' if mode=='unaddressable' else b'rejected\n'
        check((p.returncode,p.stdout,p.stderr)==(2,b'',msg),'invalid input')
        return
    check((p.returncode,p.stderr,len(p.stdout))==(0,b'',OBS if n else SIZE),
          (mode,cut,n,p.returncode,len(p.stdout),p.stderr[:480]))
    return p.stdout


def report(raw,n,resume):
    check(len(raw)==OBS,'observation length')
    check(struct.unpack_from('<QQI',raw,56)==(1+resume,n,n%8),'accounting')
    check(struct.unpack_from('<Q',raw,209)==(TARGET[n][0],),'RIP')
    # Independent byte check against the two 10-byte chip records and PIC tail.
    prefix=raw[:1236]
    key=bytes((0xdb,8,7))+bytes(5)
    check(prefix.count(key)==1,'PIC header')
    pic=prefix.index(key)-2
    master,slave=prefix[pic+1],prefix[pic+11]
    level,elcr,accepted=struct.unpack_from('<HHQ',prefix,pic+20)
    check(prefix[pic]==0 and prefix[pic+10]==2*(n==103) and
          prefix[pic+12:pic+20]==bytes((0xfd,0x70,7))+bytes(5),'PIC masks or IRR')
    check((master,slave,level,elcr,accepted)==
          (4*(103<n<111),2*(103<n<110),512*(n<108),512,2+(n>103)),'PIC state')
    wanted=(2,0x5ca11ab1,int(n>103),0,0x1101 if n==122 else 0,
            1280 if n==122 else 0,720 if n==122 else 0)
    check(struct.unpack_from('<7I',raw,1236+0x20000)==wanted,'guest result')
    disk=raw[RAM:RAM+DISK]
    page=raw[RAM+DISK+QUEUE:-QUEUE]
    check(len(page)==GPU,'GPU RAM size')
    for data,cursor,total in ((disk,0x102,2),(disk,0x182,2),
                              (page,0x202,1),(page,0x402,1),(page,0x1202,0),(page,0x1402,0)):
        check(struct.unpack_from('<H',data,cursor)==(total,),'ring cursor')
    check(struct.unpack_from('<II',page,0x404)==(0,408),'used ring')
    check(struct.unpack_from('<I',page,0xa000)==(0x1101,),'response')
    check(struct.unpack_from('<III',page,0xa020)==(1280,720,1),'dimensions')
    for pos,slots,irq in ((RAM+DISK,[2],0),(OBS-QUEUE,[1,0],int(n<108))):
        q=struct.unpack_from('<55Q',raw,pos)
        check(q[4:6]==(15,irq),'device status or IRQ')
        check(not any(q[7+6*len(slots):]),'untouched queues')
        for index,cursor in enumerate(slots):
            i=7+6*index
            check(q[i+4:i+6]==(1,cursor),'active queue')
            if len(slots)==2:
                base=0x200000000+0x1000*index
                check(q[i:i+4]==(base,base+0x200,base+0x400,8),'GPU layout')
    return sha(page),level//512,accepted,master,slave


def verify(exe):
    run(exe,'unaddressable',0,0,reject=True)
    images={}
    check(SEALS.keys()==CUTS.keys(),'cut inventory')
    for cut,(n,rip) in CUTS.items():
        prefix=images[cut]=run(exe,'stop',cut,0)
        check(prefix==run(exe,'oracle',cut,0) and sha(prefix)==SEALS[cut],'oracle prefix')
        check(struct.unpack_from('<QQI',prefix,56)==(1,n,n%8) and
              struct.unpack_from('<Q',prefix,209)==(rip,),'prefix position')
        print(f'cut={cut} retired={n} rip={rip:#x} sha256={sha(prefix)}')
    suffix=None
    for n,(rip,seal) in TARGET.items():
        direct=run(exe,'stop',0,n)
        check(direct==run(exe,'oracle',0,n) and sha(direct)==seal,'direct')
        observation=report(direct,n,False)
        gpu,level,accepts,master,slave=observation
        if suffix is None:
            suffix=direct[RAM:-QUEUE]
        check(suffix==direct[RAM:-QUEUE],'disk or GPU RAM changed after notify')
        for cut,prefix in images.items():
            resumed=run(exe,'resume',cut,n,prefix)
            check(report(resumed,n,True)==observation,'GPU or PIC state')
            check(resumed==direct[:56]+b'\x02'+direct[57:],'observation mismatch')
        print(f'retired={n} rip={rip:#x} irq9={level} accepts={accepts} '
              f'isr={master}/{slave} direct={seal} resumed={sha(resumed)}')
    print(f'bytes={OBS} pairs=28 calls=1,2 difference=56 disk=2 control=1 cursor=0 gpu_ram={gpu}')
    prefix=images[22]
    split=SIZE-131285
    bad=[b'',prefix[:-1],prefix+b'X',images[8],images[18],images[27],direct,resumed,
         prefix[:split]+images[27][split:],images[27][:split]+prefix[split:]]
    for pos in (56,64,72,209,1236+0x10000+359,1236+0x12000,1236+0x12000+21,
                1236+0x22000+0x71*16,1236+0x72018,RAM+0x102,RAM+0x182,split-244+118,
                split,split+24,split+213+65536,SIZE-1):
        changed=bytearray(prefix)
        changed[pos]^=1
        bad.append(changed)
    for payload in bad:
        run(exe,'resume',22,122,payload,reject=True)
    print(f'irq5=2 irq9=1 guest_ack=1 slave_eoi=1 master_eoi=1 iretq=1 halted=1 '
          f'GET_DISPLAY=1280x720 submits=0 rejected={len(bad)} PASS')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',required=True,type=Path)
    parser.add_argument('--ubsan',action='store_true')
    args=parser.parse_args()
    check(len(os.sched_getaffinity(0))==1 and os.getpriority(os.PRIO_PROCESS,0)==19,
          'use nice -n 19 taskset -c ONE_CPU')
    with tempfile.TemporaryDirectory(dir='/tmp',prefix='irq9-') as name:
        verify(build(args.root.resolve(strict=True),Path(name),args.ubsan))
