#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cold CPU, RAM, PIC and VirtIO checkpoints on an in-memory synthetic disk."""
import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile
import types


HERE = Path(__file__).resolve().parent
BASE = 'p1-synthetic-checkpoint-20261220'
BLOCK = 'p1-drained-mmio-block-20261220'
RING = 'p1-virtio-rebind-20261220'
DEPS = ['5b096b021b9f537112365f0af3894d630a5505b25b25b573456edb2e1d37aa8e',
        'ae1613a6c8674ee25e51492753ac176492ac38217c2e3138408d3b9ecc0a247f']
FULL = 'a8747342476ba9cce0a2375e12375584deb0cfe60586b36eb246acbb314b6942'
RAM = 2*1024*1024
DMA = RAM+1236
RECORD = DMA+4096
TOTAL = RECORD+244


def check(ok, field):
    if not ok:
        raise ValueError(field)


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def source(path, expected):
    raw = path.read_bytes()
    check(sha(raw)==expected, path.name)
    return raw


def build(root, tmp, ubsan, qemu):
    evidence = root/'docs/evidence'
    prior = evidence/BASE/'run_checkpoint.py'
    lib = types.ModuleType('cpu_fixture')
    lib.__file__ = str(prior)
    exec(compile(source(prior,'70b5837301dee666c927cada6629c503d73342eabf2e01146b78869d626d7d8a'),
                 str(prior),'exec'),lib.__dict__)
    source(evidence/BASE/'checkpoint.c','75ca4861115732b7bb8ef3508192603e3fc6a0612573780849022aeb58cc3ee1')
    source(evidence/RING/'rebind_block.c','da2e47d01d1c359bad8c05643594bb94037fb928757509db98fad7e0ffe68e21')
    block = source(evidence/BLOCK/'resume_block.c',
                   '46fa1d63242fbd1c3a8429b423e9201f656d6dbacf5d300de68843fc11291ddd')
    joint = (HERE/'checkpoint.c').read_bytes()
    token = b'#include "block_fixture.inc"'
    check(block.count(b'int main(void) {')==joint.count(token)==1,'fixture imports')
    block = block.replace(b'int main(void) {',b'int prior_block_main(void) {')
    (tmp/'checkpoint.c').write_bytes(joint.replace(token,block))
    lib.HERE = tmp
    lib.SOURCES.append('virtio_block')
    lib.FLAGS.extend(['-I'+str(evidence),'-I'+str(evidence/RING)])
    exe,meta = lib.build(root,tmp,ubsan,qemu)
    check(meta['source_set_sha256']==DEPS[qemu],'dependency drift')
    print(f"compiler={meta['compiler']} ubsan={ubsan} qemu={qemu}")
    print(f"dependencies={meta['source_files']} sha256={DEPS[qemu]}")
    print(f"fixture={sha(joint)} runner={sha(Path(__file__).read_bytes())}")
    return exe


def verify(exe, qemu):
    cmd = ['qemu-aarch64','-cpu','cortex-a57',str(exe)] if qemu else [str(exe)]
    syncs = []
    def run(mode, cut, record=b'', reject=False):
        test = subprocess.run([*cmd,mode,str(cut)],cwd=exe.parent,input=record,
                              capture_output=True,timeout=30)
        err, raw = test.stderr.splitlines(), test.stdout
        if reject:
            msgs = [b'rejected'] + ([b'native replay total syncs=0'] if qemu else [])
            check(test.returncode==2 and not raw and err==msgs,('invalid image accepted',err))
            return
        check(test.returncode==0 and len(err)==1+qemu,(mode,cut,err))
        digest, zero, one, trace = err[0].decode('ascii').split()
        check(len(raw)==TOTAL and sha(raw)==digest,'wire size and seal')
        resume = mode=='resume'
        done = resume or cut==35
        check((int(zero),int(one))==(int(not resume),int(done)),'reads in this process')
        levels = ('010' if cut==19 else '1010') if resume else ('01010' if done else '010' if cut==19 else '01')
        check(trace==levels,'line history')
        check_wire(raw,35 if done else cut,1+resume)
        if qemu:
            label = b'native replay total syncs='
            check(err[1].startswith(label) and int(err[1][len(label):])>0,'no new code')
            if resume:
                syncs.append(int(err[1][len(label):]))
        return raw

    baseline = run('oracle',35)
    check(sha(baseline)==FULL and baseline==run('pause',35),'continuous reference')
    print(f'continuous={FULL} reads=1,1 levels=01010')
    checkpoints = {}
    for cut in (15,17,19):
        raw = checkpoints[cut] = run('pause',cut)
        check(raw==run('oracle',cut),'different prefix')
        resumed = run('resume',cut,raw)
        check(resumed==baseline[:56]+b'\x02'+baseline[57:],'unexpected final difference')
        print(f'cut={cut} sha256={sha(raw)} restored_reads=0,1')
    print(f'resumed={sha(resumed)} accepted_irqs=2 used=2 retired=35 differing_byte=56')
    prefix = checkpoints[17]
    invalid = [b'',prefix[:-1],prefix+b'X',baseline,checkpoints[15],checkpoints[19]]
    for offset in (8,56,72,81+16*8,1236+0x8efd8,DMA+0x102,DMA+0x182,DMA+0x260,
                   RECORD+104,RECORD+118,RECORD+145,RECORD+164,RECORD+212):
        bad = bytearray(prefix)
        bad[offset] ^= 1
        invalid.append(bad)
    for record in invalid:
        run('resume',17,record,True)
    print(f'rejected={len(invalid)} fresh_restore_syncs={syncs}')
    print('PASS synthetic cold CPU + RAM + PIC + drained MMIO block')


def check_wire(w,n,calls):
    def le(pos,width):
        return int.from_bytes(w[pos:pos+width],'little')
    check(struct.unpack_from('<QQI',w,56)==(calls,n,n%8),'accounting')
    check(le(81+8*16,8)=={15:0x10040,17:0x11003,19:0x11008,35:0x10063}[n],'guest RIP')
    page, reg = w[DMA:RECORD], w[RECORD:]
    disk = bytes((i*13 + (i//512)*79 + 7) % 256 for i in range(1024))
    check(reg[:8]==b'SKRBMM01' and reg[180:212].hex()==sha(page) and reg[212:].hex()==sha(disk),
          'block record digests')
    check(le(RECORD+80,8)==0x100000020 and le(RECORD+100,4)==15,'negotiated RO transport')
    count = 2 if n==35 else 1
    check(le(RECORD+118,2)==le(DMA+0x102,2)==le(DMA+0x182,2)==count,'drained queue')
    for i in range(count):
        base = 0x260+i*1024
        check(page[base:base+512]==disk[i*512:i*512+512] and page[base+512]==0,'sector contents')
        check(struct.unpack_from('<II',page,0x184+8*i)==(3*i,513),'used descriptor')
    if count==1:
        check(page[0x660:0x860]==b'\xa5'*512 and page[0x860]==255,'premature second completion')
    check(reg[144:146]==bytes((32*(n==15),32*(n in (17,19)))),'PIC IRR/ISR')
    check(le(RECORD+164,2)==32*(n<19) and le(RECORD+104,4)==(n<19),'level and ACK')
    check(le(RECORD+168,8)==(2 if n==35 else int(n>=17)),'accepted IRQ count')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',type=Path,required=True)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--ubsan',action='store_true')
    modes.add_argument('--qemu',action='store_true')
    arg = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='combined-') as name:
        verify(build(arg.root.resolve(strict=True),Path(name),arg.ubsan,arg.qemu),arg.qemu)
