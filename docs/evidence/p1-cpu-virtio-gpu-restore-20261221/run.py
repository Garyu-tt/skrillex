#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Single-core local integration of the public CPU/block and GPU negotiation fixtures."""
import argparse
import ast
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess
import tempfile

HERE=Path(__file__).resolve().parent
CPU='p1-cpu-block-restore-20261220'
GPU='p1-gpu-negotiation-restore-20261220'
BASE='p1-synthetic-checkpoint-20261220'
BLOCK='p1-drained-mmio-block-20261220'
RING='p1-virtio-rebind-20261220'
COLD='p1-cold-gpu-20261220'
TOTAL=2102728
SIZE=TOTAL+131285


def check(ok,why):
    if not ok:
        raise ValueError(why)


def sha(raw):
    return sha256(raw).hexdigest()


def read(path,expected):
    raw=path.read_bytes()
    check(sha(raw)==expected,'source drift '+path.name)
    return raw.decode('ascii')


def edit(src,a,b):
    check(src.count(a)==1,'ambiguous fixture anchor '+a)
    return src.replace(a,b)


def fixtures(root,tmp):
    ev=root/'docs/evidence'
    manifest=read(ev/GPU/'sources.sha256','5b08ad442c4d34f37ea1fd3ffbc59d60af0c4538ff91b4a9aa98f22f7bc84139')
    for line in manifest.splitlines():
        digest,name=line.split()
        check(sha((root/name).read_bytes())==digest,name)
    cpu=read(ev/CPU/'checkpoint.c','4f89c125c59ee542396024d96030b198c14909efc30e21f8cd4d24a35ef39c0e')
    block=read(ev/BLOCK/'resume_block.c','46fa1d63242fbd1c3a8429b423e9201f656d6dbacf5d300de68843fc11291ddd')
    read(ev/RING/'rebind_block.c','da2e47d01d1c359bad8c05643594bb94037fb928757509db98fad7e0ffe68e21')
    read(ev/BASE/'checkpoint.c','75ca4861115732b7bb8ef3508192603e3fc6a0612573780849022aeb58cc3ee1')
    (tmp/'cpu.inc').write_text(edit(cpu,'int main(int argc,','int prior_cpu_block(int argc,'))
    (tmp/'block_fixture.inc').write_text(edit(block,'int main(void)','int prior_block_main(void)'))
    gpu=read(ev/GPU/'negotiation.c','290c880c5b7a34407753eb15c1de677110ca0d5fa880fd1fb84d11a15a6de416')
    (tmp/'negotiation.inc').write_text(edit(gpu,'int main(void)','int prior_gpu_main(void)'))
    # Keep both maps identical and within the unmodified 36-bit CPU profile.
    fixture=(root/'tests/virtio_gpu_fixture.h').read_text()
    fixture=edit(fixture,'0x1900000000','0x200000000')
    (tmp/'fixture.inc').write_text(edit(fixture,'0x40000000','0xf0003000'))
    cold=(ev/COLD/'gpu_cold.c').read_text()
    # Same test-only adjustments as p1-gpu-negotiation-restore plus the IRQ9 mirror.
    for a,b in [('int main(void)','int prior_fixture_main(void)'),
                ('host_quiet(const Trial *t)','host_quiet(const Trial *t,unsigned resets)'),
                ('m->resets || m->cursors','m->resets!=resets || m->cursors'),
                ('host_quiet(t)','host_quiet(t,0)'),
                ('contract(const Trial *t)','contract(const Trial *t,unsigned events)'),
                ('d->events!=1)','d->events!=events)'),('contract(t)','contract(t,1)'),
                ('uint32_t version=1','uint32_t version=0'),
                ('if (d->backend.capset(d->backend.context,','Mock probe={0}; if (d->backend.capset(&probe,'),
                ('static void irq9(void *opaque,unsigned level) {',
                 'static void irq9(void *opaque,unsigned level) {\n'
                 '    CHECK(cpu_pic && skr_x64_pic8259_set_irq(cpu_pic,REPLAY_GPU_IRQ,level));')]:
        cold=edit(cold,a,b)
    (tmp/'cold_fixture.h').write_text(cold)
    builder=read(ev/BASE/'run_checkpoint.py','70b5837301dee666c927cada6629c503d73342eabf2e01146b78869d626d7d8a')
    # Read constant source names, never run prior drivers.
    assignment=next(a for a in ast.parse(builder).body if isinstance(a,ast.Assign) and a.targets[0].id=='SOURCES')
    return ast.literal_eval(assignment.value.func.value).split()+['virtio_block']


def build(root,tmp,sanitize):
    sources=fixtures(root,tmp)
    ev=root/'docs/evidence'
    flags=['-std=c11','-O0','-D_GNU_SOURCE','-DSKR_X64_SYSTEM_CANONICAL_PAIR','-DSKR_DIAGNOSTIC_TRACK_OS_XMM',
           '-Wall','-Wextra','-Wpedantic','-Werror','-UNDEBUG']
    if sanitize:
        flags+=['-fsanitize=undefined','-fno-sanitize-recover=all']
    flags+=['-I'+str(p) for p in (root/'include',root/'source',root/'tools/linux',root/'tools/virgl',
                                 root/'tests',ev,ev/RING,tmp)]
    objs=[]
    deps={}
    env=dict(os.environ,TMPDIR=str(tmp))
    for src in [root/'source'/(name+'.c') for name in sources]+[HERE/'gpu.c',HERE/'joint.c']:
        obj=tmp/(src.stem+'.o')
        subprocess.run(['cc',*flags,'-MMD','-c',src,'-o',obj],cwd=tmp,env=env,check=True,timeout=120)
        objs.append(obj)
        lines=obj.with_suffix('.d').read_text().replace('\\\n',' ').split(':',1)[1]
        for token in lines.replace('\\ ','\0').split():
            path=Path(os.path.normpath(token.replace('\0',' ')))
            if path.parent in (tmp,HERE):
                continue
            key=path.relative_to(root).as_posix()
            if key not in deps:
                deps[key]=sha(path.read_bytes())
    seal=sha(''.join(f'{v}  {k}\n' for k,v in sorted(deps.items())).encode())
    check(len(deps)==73 and seal=='ebd405927996b67573f673cdf1da9aa539b74370aa14de17aa34489e3bf57bdd',
          'public dependency set changed')
    print(f'public_dependencies={len(deps)} sha256={seal}',flush=True)
    exe=tmp/'witness'
    subprocess.run(['cc',*flags,*objs,'-Wl,--wrap=skr_machine_map_mmio','-o',exe],cwd=tmp,env=env,check=True,timeout=120)
    return exe


CUTS={8:(23,0x10086),18:(33,0x100e4),22:(37,0x1010c),27:(42,0x1012f)}
BASELINE='690ec8b1b6abf7623f320e827fd44068aa81d141b050a0ac1e971a5f2e0e430a'
RESUMED='8ecc6afb254013194cd7e778aa1c03e2017242fc3a5ea0f2e3ce8a4f487aa0a4'
QUERY='6367c321347f93aeacbb8ce2ca948193e3a600b1c198048c2e7232fd71096bb0'


def verify(exe):
    def run(mode,cut,data=b'',reject=False):
        result=subprocess.run([exe,mode,str(cut)],cwd=exe.parent,input=data,capture_output=True,timeout=20)
        raw=result.stdout
        if reject:
            line=b'unaddressable retired=14 status=11\n' if mode=='unaddressable' else b'rejected\n'
            check((result.returncode,raw,result.stderr)==(2,b'',line),'invalid refusal')
            return
        done=mode=='resume' or not cut
        check(result.returncode==0 and len(raw)==SIZE and result.stderr==((QUERY+'\n').encode() if done else b''),
              (mode,cut,result.returncode,result.stderr[:200]))
        n,rip=(66,0x10168) if done else CUTS[cut]
        check(struct.unpack_from('<QQI',raw,56)==(1+(mode=='resume'),n,n%8),'accounting')
        check(struct.unpack_from('<Q',raw,81+16*8)==(rip,),'guest RIP')
        page=raw[2098388:TOTAL-244]
        disk=raw[TOTAL-244:TOTAL]
        count=1+done
        check(disk[:8]==b'SKRBMM01' and disk[180:212].hex()==sha(page),'block page')
        for x,pos in ((page,0x102),(page,0x182),(disk,118)):
            check(struct.unpack_from('<H',x,pos)==(count,),'drained block')
        check(disk[104]==disk[164]//32==int(not done),'IRQ5')
        check(struct.unpack_from('<Q',disk,168)==(2*done,),'IRQ accepts')
        image=raw[TOTAL:]
        steps=27 if done else cut
        stage={8:0,18:4,22:6,27:7}[steps]
        check(struct.unpack_from('<8sIIQ',image)==(b'VGPUNEG1',0,stage,3),'GPU stage and polls')
        check(not any(image[24+steps*7:213]),'unexecuted transcript')
        check(image[213:]==bytes(65536)+struct.pack('<I',0x5ca11ab1)+bytes(65532),'GPU memory')
        check(struct.unpack_from('<II',raw,1236+0x20000)==((2,0x5ca11ab1) if done else (0,0)),'guest readback')
        return raw

    run('unaddressable',0,reject=True)
    full=run('oracle',0)
    check(sha(full)==BASELINE and full==run('stop',0),'uninterrupted')
    print(f'bytes={SIZE} retired=66 calls=1 continuous={BASELINE}')
    images={}
    for step,(n,rip) in CUTS.items():
        raw=images[step]=run('stop',step)
        check(raw==run('oracle',step),'prefix differs')
        result=run('resume',step,raw)
        check(result==full[:56]+b'\x02'+full[57:] and sha(result)==RESUMED,'continuation differs')
        print(f'operations={step} retired={n} rip={rip:#x} sha256={sha(raw)}')
    print(f'resumed={RESUMED} calls=2 differing_byte=56 fresh_reads=0,1 irq5=2')
    print(f'postcheck=GET_DISPLAY width=1280 height=720 irq9=1 submits=0 gpu_ram={QUERY}')
    prefix=images[22]
    invalid=[b'',prefix[:-1],prefix+b'X',full,images[8],images[18],images[27],
             prefix[:TOTAL]+images[27][TOTAL:],images[27][:TOTAL]+prefix[TOTAL:]]
    for raw in invalid:
        run('resume',22,raw,reject=True)
    offsets=(56,64,72,81+16*8,1236+0x72018,2098388+0x102,2098388+0x182,TOTAL-244+118,
             TOTAL-244+164,TOTAL,TOTAL+8,TOTAL+12,TOTAL+16,TOTAL+24,TOTAL+24+22*7,
             TOTAL+213+65536,SIZE-1)
    for pos in offsets:
        raw=bytearray(prefix)
        raw[pos]^=1
        run('resume',22,raw,reject=True)
    print(f'rejected_images={len(invalid)+len(offsets)} invalid_map=1 live_mutations=11x4 PASS')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',required=True,type=Path)
    parser.add_argument('--ubsan',action='store_true')
    args=parser.parse_args()
    check(len(os.sched_getaffinity(0))==1 and os.getpriority(os.PRIO_PROCESS,0)==19,
          'use nice -n 19 taskset -c ONE_CPU')
    with tempfile.TemporaryDirectory(dir=HERE) as name:
        verify(build(args.root.resolve(strict=True),Path(name),args.ubsan))
