#!/usr/bin/env python3
"""Check installed Depends/Pre-Depends, including versioned virtual Provides.

Reads only the previous static image audit JSON. Host dpkg is used solely as
a Debian version comparator; no guest executable or package maintainer script
is run. Recommends and Suggests are outside this check's scope.
"""
from collections import defaultdict, deque
from functools import lru_cache
from pathlib import Path
import hashlib, json, re, subprocess

D=Path(__file__).resolve().parent
raw=(D/'result.json').read_bytes();audit=json.loads(raw)
status_entry=audit['files']['/var/lib/dpkg/status']
status=(D/status_entry['local']).read_bytes()
assert hashlib.sha256(status).hexdigest()==status_entry['sha256']
packages={}
for block in status.decode().split('\n\n'):
    fields={};last=None
    for line in block.splitlines():
        if line.startswith((' ','\t')):
            assert last is not None,('orphan continuation',line)
            fields[last]+=' '+line.strip()
        else:
            assert re.match(r'^[A-Za-z0-9][A-Za-z0-9-]*:',line),line
            last,_,value=line.partition(':');fields[last]=value.lstrip(' ')
    if fields:
        assert fields['Package'] not in packages,fields['Package']
        assert not any(c.isspace() for c in fields['Version']),fields['Version']
        packages[fields['Package']]=fields
(D/'package-status-corrected.json').write_text(json.dumps({'status_sha256':status_entry['sha256'],'packages':packages},indent=2)+'\n')
installed={k:v for k,v in packages.items() if v.get('Status')=='install ok installed'}
pattern=re.compile(r'^([a-z0-9][a-z0-9+.-]*)(?::([a-z0-9-]+))?(?:\s*\((<<|<=|=|>=|>>)\s*([^()\s]+)\))?$')
def parse(text):
    m=pattern.fullmatch(text.strip())
    assert m,('unsupported dependency syntax',text)
    return {'name':m[1],'qualifier':m[2],'relation':m[3],'version':m[4]}
providers=defaultdict(list)
for name,p in installed.items():
    providers[name].append({'package':name,'version':p['Version'],'via':'installed-name','architecture':p['Architecture']})
    for text in p.get('Provides','').split(','):
        if not text.strip():continue
        item=parse(text);assert item['relation'] in (None,'=') and item['qualifier'] is None
        providers[item['name']].append({'package':name,'version':item['version'],'via':'Provides','architecture':p['Architecture']})
@lru_cache(maxsize=None)
def compare(version,relation,required):
    p=subprocess.run(['/usr/bin/dpkg','--compare-versions',version,relation,required],capture_output=True,timeout=5)
    assert p.returncode in (0,1),(version,relation,required,p.stderr.decode())
    return p.returncode==0
def candidates(requirement):
    q=requirement['qualifier']
    assert q in (None,'any','native','amd64'),('unsupported architecture qualifier',q)
    result=[]
    for candidate in providers[requirement['name']]:
        if candidate['architecture'] not in ('amd64','all'):continue
        if requirement['relation']:
            if candidate['version'] is None:continue
            if not compare(candidate['version'],requirement['relation'],requirement['version']):continue
        result.append(candidate)
    return result
roots=['plasma-desktop','plasma-workspace-wayland','kwin-wayland','sddm','xserver-xorg-core','xwayland','mesa-libgallium','libgl1-mesa-dri','libegl-mesa0','libgbm1','libdrm2','libpam-systemd','dbus-user-session','qtwayland5']
queue=deque(roots);visited=set();checks=[];missing=[]
while queue:
    package=queue.popleft()
    if package in visited:continue
    visited.add(package)
    p=installed.get(package)
    if p is None:missing.append({'package':package,'reason':'not install ok installed'});continue
    for field in ('Pre-Depends','Depends'):
        for group in p.get(field,'').split(','):
            if not group.strip():continue
            alternatives=[parse(item) for item in group.split('|')]
            matches=[candidate for a in alternatives for candidate in candidates(a)]
            check={'package':package,'field':field,'expression':group.strip(),'candidates':matches,'selected':matches[0] if matches else None}
            checks.append(check)
            if matches:queue.append(matches[0]['package'])
            else:missing.append(check)
report={'schema':'p1-stock-package-dependencies-v2','source_sha256':audit['source_sha256'],'source_result_sha256':hashlib.sha256(raw).hexdigest(),'status_sha256':status_entry['sha256'],'status_parser_note':'v1 main-audit parser did not recognize empty field headers; corrected metadata was regenerated from the unchanged, hash-verified dpkg status bytes; main ELF/file scan remains unchanged','roots':roots,'scope':'selected installed-package Depends and Pre-Depends closure; first installed satisfying alternative; Recommends/Suggests excluded; amd64/all only','checked_packages':sorted(visited),'checks':checks,'unsatisfied':missing,'passed':not missing,'comparison_count':compare.cache_info().currsize}
(D/'package-dependencies.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({k:v for k,v in report.items() if k not in ('checks','checked_packages')},indent=2))
print('packages',len(visited),'checks',len(checks))
