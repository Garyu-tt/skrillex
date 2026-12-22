#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Overlay the pinned Xvfb check in an unused work directory and measure its TB stream."""
from hashlib import sha256
import json
from pathlib import Path
import subprocess as sp
import sys

HERE = Path(__file__).resolve().parent
LAB = 'docs/evidence/p1-native18-xmessage-20261221'
SEAL = 'e4dff6ed2df8269b42d3d11dba11e7fd8108167698b7757576d7b73b0e6904cb'


def edit(src, old, new):
    if src.count(old) != 1:
        raise ValueError('source changed')
    return src.replace(old, new)


def prepare(root, target):
    base = root / LAB
    target.mkdir(mode=0o700)
    if sha256((base/'SHA256SUMS').read_bytes()).hexdigest() != SEAL:
        raise ValueError('reference digest')
    sp.run(['sha256sum','--quiet','-c','SHA256SUMS'],cwd=base,check=True)
    for line in (base/'SHA256SUMS').read_text().splitlines():
        digest,name = line.split('  ')
        data = (base/name).read_bytes()
        if sha256(data).hexdigest() != digest:
            raise ValueError('changed reference')
        (target/name).write_bytes(data)
    run = (target/'run.sh').read_text()
    run = edit(run, '    --ro-bind "$here/measure.py"',
               '    --ro-bind "$here/paired" /run/paired --ro-bind "$here/measure.py"')
    run = edit(run, 'python3 -IB "$here/compare.py"',
               'python3 -IB "$here/split.py" result.json\npython3 -IB "$here/compare.py"')
    (target/'run.sh').write_text(run)
    measure = (target/'measure.py').read_text()
    measure = edit(measure,'            counts=Counter()', '''            counts=Counter()
            stream=bytearray()''')
    measure = edit(measure,'                        counts[int(m[2],16)]+=1',
                   '''                        pc=int(m[2],16)
                        counts[pc]+=1
                        stream.extend(pc.to_bytes(8,'little'))''')
    measure = edit(measure, '            print(json.dumps(result,sort_keys=True,indent=2))',
                   '''            run=sp.run(['/run/paired'],input=stream,capture_output=True,timeout=10,check=True)
            data=json.loads(run.stdout)
            require(data['entries']==len(stream)//8==sum(counts.values()), 'count')
            data.update(pc_stream_sha256=hashlib.sha256(stream).hexdigest(),distinct=len(counts))
            print(json.dumps(dict(client=result,simulation=data),sort_keys=True,indent=2))''')
    (target/'measure.py').write_text(measure)
    (target/'split.py').write_text("""import json,sys
from pathlib import Path
file=Path(sys.argv[1])
r=json.loads(file.read_bytes())
with Path('simulation.json').open('x') as out:
    print(json.dumps(r['simulation'],sort_keys=True,indent=2),file=out)
file.write_text(json.dumps(r['client'],sort_keys=True,indent=2)+'\\n')
""")
    sp.run(['gcc','-O2','-Wall','-Wextra','-Werror','-std=c11','-static',
            str(HERE/'paired.c'),'-o',str(target/'paired')],check=True)
    files=sorted(p for p in target.iterdir() if p.is_file())
    (target/'SHA256SUMS').write_text(''.join(f'{sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
                                            for p in files))
    return target/'run.sh'


def run(inputs, output):
    if len(inputs)!=4:
        raise ValueError('require checkout, debs, libraries and original executable')
    output.mkdir(mode=0o700)
    script=prepare(inputs[0],output/'harness')
    samples=[]
    for trial in range(3):
        work=output/str(trial)
        sp.run(['bash',script,*inputs,work],check=True)
        a=json.loads((work/'simulation.json').read_bytes())
        b=json.loads((work/'result.json').read_bytes())
        if a['entries'] != b['entries'] or b['candidate_unsupported_blocks'] != 0:
            raise ValueError('incomplete decode')
        a.update(client_sha256=sha256((work/'result.json').read_bytes()).hexdigest(),
                 blocks=b['blocks'])
        samples.append(a)
    if len({s['pc_stream_sha256'] for s in samples}) != len(samples):
        raise ValueError('duplicate trace')
    with (output/'samples.json').open('x') as out:
        print(json.dumps(samples,sort_keys=True,indent=2),file=out)


if __name__=='__main__':
    args=[Path(x).absolute() for x in sys.argv[1:]]
    run(args[:-1],args[-1])
