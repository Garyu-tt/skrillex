# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent comparison of the PC simulator, using the earlier Python indexes."""
import ast
from hashlib import sha256
import json
from pathlib import Path
import random
import subprocess as sp
import tempfile
import unittest

HERE=Path(__file__).resolve().parent
REF=HERE.parent/'p1-native12-xorg-tb-20261220'/'xorg_tb.py'
SEAL='857159f401c216b8c0914456b073b74a6426093f2781e17965ee4c72ca7c84eb'
POLICIES=('stock2','mixed2','stock4','mixed4','skew','reverse')


def indexes():
    code=REF.read_bytes()
    if sha256(code).hexdigest()!=SEAL:
        raise ValueError('reference index')
    env={'MASK':2**64-1}
    tree=ast.parse(code)
    tree.body=[node for node in tree.body if isinstance(node,ast.FunctionDef)
               and node.name in ('mixed','original')]
    exec(compile(tree,str(REF),'exec'),env)
    return env['original'],env['mixed']


def oracle(seq,policy):
    a,b=indexes()
    slots={}
    last={}
    outcomes=[]
    checks=0
    for pos,pc in enumerate(seq):
        if policy in ('skew','reverse'):
            left,right=(a,b) if policy=='skew' else (b,a)
            choices=[(0,left(pc)%768),(1,right(pc)%768)]
        else:
            width=int(policy[-1])
            row=(a if policy.startswith('stock') else b)(pc)%(1536//width)
            choices=[(way,row) for way in range(width)]
        for slot in choices:
            checks+=1
            if slots.get(slot)==pc:
                outcomes.append(0)
                break
        else:
            outcomes.append(1)
            slot=min(choices,key=lambda p:last.get(p,-1))
            slots[slot]=pc
        last[slot]=pos
    return checks,outcomes


class TestPair(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.bin=Path(cls.tmp.name)/'paired'
        sp.run(['gcc','-std=c11','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined',
                '-fno-sanitize-recover=all',str(HERE/'paired.c'),'-o',str(cls.bin)],check=True)

    def verify(self,seq):
        data=b''.join(pc.to_bytes(8,'little') for pc in seq)
        got=sp.run([self.bin],input=data,check=True,capture_output=True,timeout=10)
        self.assertFalse(got.stderr)
        expected={}
        base=oracle(seq,'stock2')[1]
        for policy in POLICIES:
            checks,m=oracle(seq,policy)
            expected[policy]=dict(misses=sum(m),tag_checks=checks,
                                  lost=sum(i<j for i,j in zip(base,m)),
                                  saved=sum(i>j for i,j in zip(base,m)))
        self.assertEqual(json.loads(got.stdout),dict(entries=len(seq),policies=expected))
        return expected

    def test_zero_and_full_width(self):
        for pc in (0,1,2**64-1,2**63):
            outcomes=self.verify([pc]*23)
            self.assertTrue(all(v['misses']==1 for v in outcomes.values()))

    def test_empty_and_fragments(self):
        for data in (b'',b'?',bytes(7),bytes(9),bytes(23)):
            p=sp.run([self.bin],input=data,capture_output=True)
            self.assertEqual((p.returncode,p.stdout,p.stderr),(2,b'',b''))

    def test_aliases_and_evictions(self):
        a,b=indexes()
        for f,name in ((a,'stock'),(b,'mixed')):
            group=[pc for pc in range(50000) if f(pc)%768==0][:5]
            self.assertEqual(len(group),5)
            v=self.verify(group[:3]*7)
            self.assertEqual(v[name+'2']['misses'],21)
            self.assertEqual(v[name+'4']['misses'],3)
            self.verify(group*19+group[-3:]*11)

    def test_mixed_working_sets(self):
        r=random.Random(3107)
        pcs=[r.getrandbits(64) for _ in range(4000)]
        self.verify(pcs+[r.choice(pcs) for _ in range(10000)]+pcs[::-1])

    def test_reuse_distance(self):
        pages=[i*4096 for i in range(1100)]
        self.verify(pages*3+pages[::-1]*3)

    def test_samples(self):
        samples=json.loads((HERE/'samples.json').read_bytes())
        self.assertEqual(len(samples),3)
        self.assertEqual(len({s['pc_stream_sha256'] for s in samples}),3)
        for s in samples:
            p=s['policies']
            self.assertEqual(set(p),set(POLICIES))
            n=s['entries']
            self.assertTrue(n>=s['blocks']>=s['distinct']>0)
            for name,v in p.items():
                width=4 if name.endswith('4') else 2
                self.assertEqual(v['misses']+v['saved'],p['stock2']['misses']+v['lost'])
                self.assertTrue(s['distinct']<=v['misses']<=n)
                self.assertTrue(n+(width-1)*v['misses']<=v['tag_checks']<=width*n)


if __name__=='__main__':
    unittest.main()
