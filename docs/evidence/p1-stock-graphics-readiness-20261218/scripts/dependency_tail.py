#!/usr/bin/env python3
"""Resolve supplementary display/PAM dependencies not in the primary closure."""
from collections import deque
from pathlib import Path
import hashlib,json,os,time,traceback
BASE=Path(__file__).resolve().parent;helper=BASE/'audit_image.py'
assert hashlib.sha256(helper.read_bytes()).hexdigest()=='b16389e2a950997cc764d126ebf6b5db0a160c5e4101ee70b444f91a4d7acae6'
ns={'__file__':str(helper),'__name__':'audit_reader_only'}
exec(compile(helper.read_text().split('started=time.monotonic();reader=None;',1)[0],str(helper),'exec'),ns)
D=BASE/'dependency-tail-01';D.mkdir();ns['D']=D
a=json.loads((BASE/'result.json').read_text());s=json.loads((BASE/'supplement-01/result.json').read_text())
known={v.get('soname') for v in a['elf_graph'].values()};known.update(Path(p).name for p in a['elf_graph'])
pending=deque(sorted({name for v in s['additional_elfs'].values() for name in v['needed'] if name not in known}))
report={'schema':'p1-stock-graphics-dependency-tail-v1','whole_guest_executed':False,'mounts':[],'image_writes':False,'roots':list(pending),'main_result_sha256':hashlib.sha256((BASE/'result.json').read_bytes()).hexdigest(),'supplement_result_sha256':hashlib.sha256((BASE/'supplement-01/result.json').read_bytes()).hexdigest()}
reader=None;started=time.monotonic()
try:
    reader=ns['Image']();report['source_before']=reader.before;report['source_sha256']=reader.source_sha256
    objects={};unresolved=[]
    while pending:
        name=pending.popleft()
        if name in known:continue
        path=None
        for directory in ['/lib/x86_64-linux-gnu','/usr/lib/x86_64-linux-gnu','/lib','/usr/lib']:
            path,blob=reader.read(directory+'/'+name)
            if path:break
        if path is None:unresolved.append(name);known.add(name);continue
        info=ns['elf'](blob);assert info['kind']=='ELF64-LSB-x86-64'
        assert not info['rpath'] and not info['runpath'],'unexpected extra search path'
        objects[path]=info;known.add(name)
        pending.extend(n for n in info['needed'] if n not in known)
    report.update(objects=objects,unresolved_needed=unresolved,passed=not unresolved)
except BaseException:
    report['error']=traceback.format_exc()
finally:
    if reader:
        report['source_after']=ns['identity'](os.fstat(reader.fd));report['source_final_sha256']=ns['hash_fd'](reader.fd)
        report['source_unchanged']=report['source_after']==reader.before and report['source_final_sha256']==ns['EXPECTED']
        report['files']=reader.data;report['symlinks']=reader.links;report['stat_inventory']=reader.stats;report['commands']=reader.commands;os.close(reader.fd)
    report['elapsed_seconds']=time.monotonic()-started;(D/'result.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k not in ['files','symlinks','stat_inventory','commands']},indent=2),flush=True)
    if 'error' in report:raise SystemExit(1)
