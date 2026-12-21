#!/usr/bin/env python3
"""Preserve the pre-guest interop refusal and pin its transport correction."""
import hashlib,json,pathlib,time
D=pathlib.Path(__file__).resolve().parent
def sha(p):return hashlib.sha256(pathlib.Path(p).read_bytes()).hexdigest()
def pin(p):return dict(path=str(p),bytes=p.stat().st_size,sha256=sha(p))
def new(p,v):
    with p.open('x') as f:json.dump(v,f,indent=2);f.write('\n')
assert sha(D/'run-plan.json')=='1c3bcd53ad12fe4b484b309ef23de44d5f2c602ed2509f09feb757c84c3af9ce'
assert not (D/'run-01').exists() and not (D/'inputs/ubuntu-desktop.cow').exists()
assert 'UtilAcceptVsock' in (D/'supervisor.stderr').read_text()
p=json.loads((D/'run-plan.json').read_text())
p['supervisor_sha256']=sha(D/'run_hosted_probe_02.py')
p['attempt']=2
p['previous_attempt']=dict(guest_started=False,cow_created=False,reason='Detached WSL Windows interop socket unavailable during pre-guest memory query',
    preserved_files=[pin(D/n) for n in ('run-plan.json','plan-result.json','launch.json','supervisor.stdout','supervisor.stderr')])
p['windows_admission']='Fresh Windows host response to exact plan/PID/starttime/boot/nonce request. At most 15 seconds old. Same 4 GiB admission threshold.'
for n in ('run_hosted_probe_02.py','launch_02.py','observe_probe_02.py','prepare_attempt_02.py'):
    p['pinned_files'].append(pin(D/n))
p['created_utc']=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())
new(D/'run-plan-02.json',p)
r=dict(plan_sha256=sha(D/'run-plan-02.json'),pinned_files=len(p['pinned_files']),source_tree=p['source_tree'],whole_guest_started=False)
new(D/'plan-result-02.json',r)
print(json.dumps(r))
