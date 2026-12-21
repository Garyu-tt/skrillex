#!/usr/bin/env python3
"""Retain the DrvFS FIFO refusal; select a held anonymous pipe for stdin."""
import hashlib,json,pathlib,time
D=pathlib.Path(__file__).resolve().parent
def sha(p):return hashlib.sha256(pathlib.Path(p).read_bytes()).hexdigest()
def pin(p):return dict(path=str(p),bytes=p.stat().st_size,sha256=sha(p))
def new(p,v):
    with p.open('x') as f:json.dump(v,f,indent=2);f.write('\n')
assert sha(D/'run-plan-02.json')=='8f2f5b040212eb202bfdbb12e8170bed1fa3f9824d60d3c5d61db72a10e285f7'
assert (D/'run-01').is_dir() and list((D/'run-01').iterdir())==[]
assert not (D/'run-03').exists() and not (D/'inputs/ubuntu-desktop.cow').exists()
assert 'Operation not supported' in (D/'supervisor-02.stderr').read_text()
p=json.loads((D/'run-plan-02.json').read_text())
p['supervisor_sha256']=sha(D/'run_hosted_probe_03.py')
p['attempt']=3
p['stdin_transport']='anonymous-pipe-held-writer; no bytes sent'
p['run_path']=str(D/'run-03')
p['second_prelaunch_attempt']=dict(guest_started=False,cow_created=False,reason='DrvFS does not support mkfifo',
    preserved_empty_run_directory=str(D/'run-01'),
    preserved_files=[pin(D/n) for n in ('run-plan-02.json','plan-result-02.json','launch-02.json','supervisor-02.stdout','supervisor-02.stderr','run-admission-02-request.json','run-admission-02.json')])
for n in ('run_hosted_probe_03.py','launch_03.py','observe_probe_03.py','prepare_attempt_03.py'):
    p['pinned_files'].append(pin(D/n))
p['created_utc']=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())
new(D/'run-plan-03.json',p)
r=dict(plan_sha256=sha(D/'run-plan-03.json'),pinned_files=len(p['pinned_files']),source_tree=p['source_tree'],whole_guest_started=False)
new(D/'plan-result-03.json',r)
print(json.dumps(r))
