# SPDX-License-Identifier: GPL-3.0-or-later
"""Purely synthetic layout tests. Never read an OS file, session, binary or archived run."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE))
import verify_layout as v

CASES={
    # Independent numbers. The 1216 available/reserved split is artificial.
    1216:(1275068416,1274675200,0x4c400000,0x4c400,0x49f01000,0x49ed6000,
          (1124540,1244796,120000)),
    1280:(1342177280,1341784064,0x50400000,0x50400,0x4df01000,0x4ded6000,
          (1189520,1310332,120556))
}


def fixture(size=1216,budget=64000000):
    mapped,e820,top,pfn,initrd,node,mem=CASES[size]
    lines=['Linux version 6.8.0-151-generic artificial fixture',
           'Command line: '+v.COMMAND,
           'BIOS-e820: [mem 0x0000000000000000-0x000000000009ffff] usable',
           'BIOS-e820: [mem 0x00000000000a0000-0x00000000000fffff] reserved',
           'BIOS-e820: [mem 0x0000000000100000-0x000000001fffffff] usable',
           'BIOS-e820: [mem 0x0000000020000000-0x00000000201fffff] reserved',
           'BIOS-e820: [mem 0x0000000020200000-0x00000000401fffff] usable',
           'BIOS-e820: [mem 0x0000000040200000-0x00000000403fffff] reserved',
           f'BIOS-e820: [mem 0x0000000040400000-0x{top-1:016x}] usable',
           f'BIOS-e820: [mem 0x{top:016x}-0x00000000603fffff] reserved',
           f'last_pfn = {pfn:#x} max_arch_pfn = 0x400000000',
           f'RAMDISK: [mem {initrd:#x}-{top-1:#x}]',
           f'NODE_DATA(0) allocated [mem {node:#x}-{initrd-1:#x}]']
    if budget==256000000:
        lines.append(f'Memory: {mem[0]}K/{mem[1]}K available (22528K kernel code, 4444K rwdata, '
                     f'14472K rodata, 4948K init, 4756K bss, {mem[2]}K reserved, 0K cma-reserved)')
    raw=''.join('[    0.000000] '+x+'\r\n' for x in lines).encode('ascii')
    log=['native-kernel-zstd library=1.5.5 bzimage-bytes=15128968 bzimage-sha256='+v.KERNEL,
         f'native-kernel-zstd payload-offset=21196 payload-bytes=14891027 payload-sha256={v.PAYLOAD} '
         'frame-bytes=14891023 trailer-bytes=4',
         f'native-kernel-zstd elf-bytes=66692624 elf-sha256={v.ELF} '
         'fixed-base=0000000001000000 entry=0000000001000090 loads=4',
         f'hosted-layout=installed{size} installer-capable=0 ram-mib={size} mapped={mapped} '
         f'e820-ram={e820} kernel=15128968 initrd=38792704 initrd-at={initrd:08x}']
    for i,(off,at,n,flags) in enumerate(v.LOADS):
        log.append(f'native-kernel-zstd load={i} file-offset={off} physical={at:016x} '
                   f'file-bytes={n} memory-bytes={n} flags={flags}')
    for idx in range(1,budget//4000000+1):
        final=int(idx==budget//4000000)
        total=budget if final else idx*(489*8192)
        calls=(total+8191)//8192
        tail=f'retired={total} calls={calls} rip={0x1000000+idx:016x}'
        if not final:
            log.append('progress '+tail)
        log.append(f'runtime-stats final={final} mode=reference elapsed-ns={idx} clock-valid=1 '
                   f'{tail} results={calls} native-blocks=0 cache-hits=0 counter-overflow=0 '
                   'status=6 accounting-fault=0')
    log.append(f'stop=guest instruction budget exhausted rip={0x1000000+idx:016x} retired={budget} '
               f'opcode=f memory=0000000000000000 port=0000 calls={calls} rcx=0000000000000000')
    for names in ('rax rcx rdx rbx','rsp rbp rsi rdi','r8 r9 r10 r11','r12 r13 r14 r15'):
        log.append('guest-gpr'+''.join(f' {k}=0000000000000000' for k in names.split()))
    return raw,('\n'.join(log)+'\n').encode('ascii')


class Layout(unittest.TestCase):
    def test_numeric(self):
        for size,(mapped,usable,top,pfn,first,node,mem) in CASES.items():
            spans,e,end,start,address=v.placement(size)
            self.assertEqual((e,end,end//4096,start,address),(usable,top,pfn,first,node))
            self.assertEqual(spans[-1],(top,0x60400000,'reserved'))
            self.assertEqual(end-start,38793216)
            self.assertEqual(mem[1]*1024,e-4096)
            self.assertEqual(mapped-e,393216)
        for bad in (True,1216.0,1215,1217,1536):
            with self.assertRaises(ValueError):
                v.placement(bad)

    def test_profiles(self):
        for budget in v.LIMITS:
            small,base=v.pair(*(v.inspect(*fixture(n,budget),n,budget,b'3\n') for n in CASES))
            self.assertEqual(base['e820_usable']-small['e820_usable'],64<<20)
            self.assertEqual(small['samples'],budget//4000000)
            self.assertEqual(small['retired'],budget)
            self.assertEqual(small['last_pfn'],'0x4c400')
            self.assertEqual(small['node_data_start'],'0x49ed6000')
            self.assertEqual(small['reserved_tail'],['0x4c400000','0x603fffff'])
            if budget==64000000:
                self.assertIsNone(small['memory_kib'])
            else:
                self.assertEqual(small['memory_kib']['total'],1244796)
            with self.assertRaises(ValueError):
                v.pair(base,small)
            with self.assertRaises(ValueError):
                v.pair(small,dict(base,zstd_library='1.5.6'))

    def test_faults_and_layout(self):
        raw,log=fixture()
        for old,new in [(b'Linux version',b'Linux OLD'),(b'rootwait',b'rootdelay'),
                        (b'BIOS-e820:',b'BROKEN:'),(b'4c3fffff',b'503fffff'),
                        (b'0x00000000603fffff',b'0x00000000503fffff'),
                        (b'0x4c400 ',b'0x50400 '),(b'0x49f01000',b'0x4df01000'),
                        (b'NODE_DATA(0)',b'NODE_DATA(1)'),(b'0x49ed6000',b'0x49ed7000')]:
            with self.subTest(old=old),self.assertRaises(ValueError):
                v.inspect(raw.replace(old,new),log,1216,64000000,b'3\n')
        for bad in (fixture(1280)[0],raw*2,raw+b'Oops:\n',raw+b'Kernel panic\n',raw+b'Call Trace:\n',
                    raw+b'BIOS-e820: fabricated\n',raw+b'\x00'):
            with self.assertRaises(ValueError):
                v.inspect(bad,log,1216,64000000,b'3\n')

    def test_host_accounting_and_device_refusal(self):
        raw,log=fixture()
        for bad in (b'',b'0\n',b'3',b'3\r\n',b'137\n',b'3\n3\n'):
            with self.assertRaises(ValueError):
                v.inspect(raw,log,1216,64000000,bad)
        for old,new in [(v.KERNEL.encode(),b'f'*64),(v.ELF.encode(),b'e'*64),
                        (v.PAYLOAD.encode(),b'd'*64),(b'physical=0000000001000000',b'physical=0'),
                        (b'initrd-at=49f01000',b'initrd-at=4df01000'),(b'installer-capable=0',b'installer-capable=1'),
                        (b'accounting-fault=0',b'accounting-fault=1'),(b'status=6',b'status=5'),
                        (b'final=1',b'final=0'),(b'native-blocks=0',b'native-blocks=1'),
                        (b'counter-overflow=0',b'counter-overflow=1'),(b'mode=reference',b'mode=native'),
                        (b'elapsed-ns=2 ',b'elapsed-ns=0 '),(b'progress retired=',b'progress changed='),
                        (b'calls=489 ',b'calls=488 '),(b'results=489 ',b'results=488 '),
                        (b'stop=guest instruction budget exhausted',b'stop=guest halted'),
                        (b'rcx=0000000000000000',b'rcx=0000000000000001')]:
            self.assertIn(old,log)
            with self.subTest(old=old),self.assertRaises(ValueError):
                v.inspect(raw,log.replace(old,new,1),1216,64000000,b'3\n')
        for extra in (b'virtio-blk mode=ro',b'gpu-virgl close-ok=1',b'net-user tx-packets=0',
                      b'rng-seed-host',b'rtc-host',b'runner-call limit reached',b'profile=16',b'hlt uart-wakes=1'):
            with self.assertRaises(ValueError):
                v.inspect(raw,log+extra+b'\n',1216,64000000,b'3\n')
        for bad in (fixture(1280)[1],b'\n'.join(log.split(b'\n')[:8]+log.split(b'\n')[10:]),
                    log[:-1],log+b'\n',log+b'guest-gpr\n'):
            with self.assertRaises(ValueError):
                v.inspect(raw,bad,1216,64000000,b'3\n')

    def test_memory_requires_observation(self):
        for n in CASES:
            raw,log=fixture(n,256000000)
            short,early=fixture(n)
            with self.assertRaises(ValueError):
                v.inspect(short,log,n,256000000,b'3\n')
            with self.assertRaises(ValueError):
                v.inspect(raw+raw[len(short):],log,n,256000000,b'3\n')
            self.assertTrue(v.inspect(raw,early,n,64000000,b'3\n')['memory_kib'])
        raw,log=fixture(1216,256000000)
        for old,new in [(b'1244796K',b'1244800K'),(b'120000K',b'120004K'),
                        (b'0K cma-reserved',b'4K cma-reserved'),(b'22528K',b'22529K')]:
            with self.assertRaises(ValueError):
                v.inspect(raw.replace(old,new),log,1216,256000000,b'3\n')
        varied=raw.replace(b'120000K',b'120004K').replace(b'1124540K',b'1124536K')
        self.assertEqual(v.inspect(varied,log,1216,256000000,b'3\n')['memory_kib']['reserved'],120004)
        raw,log=fixture(1280,256000000)
        shifted=raw.replace(b'120556K',b'120560K').replace(b'1189520K',b'1189516K')
        with self.assertRaises(ValueError):
            v.inspect(shifted,log,1280,256000000,b'3\n')

    def test_path_contract(self):
        with tempfile.TemporaryDirectory(dir=HERE) as name:
            root=Path(name)
            sub=root/'reference-64M'
            sub.mkdir()
            for n in CASES:
                for ext,data in zip(('stdout','stderr','rc'),(*fixture(n),b'3\n')):
                    (sub/f'{n}.{ext}').write_bytes(data)
            fake=root/'initrd-expanded'
            fake.write_bytes(b'synthetic')
            with self.assertRaises(ValueError):
                v.examine(root)
            with self.assertRaises(ValueError):
                v.sealed(fake,9,v.INITRD)
            v.sealed(fake,9,v.digest(b'synthetic'))
            with patch.object(v,'sealed') as check:
                self.assertEqual(len(v.examine(root,kernel=root/'placeholder')),2)
                self.assertEqual(check.call_count,2)
                check.assert_any_call(fake,38792704,v.INITRD)
                check.assert_any_call(root/'placeholder',15128968,v.KERNEL)
                (sub/'1216.rc').write_bytes(b'1\n')
                with self.assertRaises(ValueError):
                    v.examine(root)


if __name__=='__main__':
    unittest.main()
