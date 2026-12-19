#!/usr/bin/env python3
"""One detached launch after an exact plan; does not retry or restart a runner."""
import hashlib,json,os,pathlib,subprocess,time
D=pathlib.Path(__file__).resolve().parent
assert not (D/'launch-03.json').exists() and not (D/'run-03').exists()
p=json.loads((D/'plan-result-03.json').read_text())
assert hashlib.sha256((D/'run-plan-03.json').read_bytes()).hexdigest()==p['plan_sha256']
argv=['/usr/bin/python3','-I','-B',str(D/'run_hosted_probe_03.py'),'--plan-sha256',p['plan_sha256']]
with (D/'supervisor-03.stdout').open('xb') as out,(D/'supervisor-03.stderr').open('xb') as err:
    q=subprocess.Popen(argv,stdin=subprocess.DEVNULL,stdout=out,stderr=err,cwd=D,close_fds=True,start_new_session=True)
s=pathlib.Path('/proc/%d/stat'%q.pid).read_text();start=s[s.rfind(')')+2:].split()[19]
r=dict(schema='skrillex-hosted-native06-launch-v1',supervisor_pid=q.pid,supervisor_starttime=start,command=argv,
       wsl_boot_id=pathlib.Path('/proc/sys/kernel/random/boot_id').read_text().strip(),plan_sha256=p['plan_sha256'],
       utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),physical_execution=False)
with (D/'launch-03.json').open('x') as f:json.dump(r,f,indent=2);f.write('\n');f.flush();os.fsync(f.fileno())
print(json.dumps(r),flush=True)
