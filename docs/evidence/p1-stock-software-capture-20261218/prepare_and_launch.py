#!/usr/bin/env python3
from pathlib import Path
import subprocess, json, hashlib, time, sys
D = Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-capture-01')
def write(name,obj):
    with (D/name).open('x') as f: json.dump(obj,f,indent=2);f.write('\n')
start = time.monotonic()
with (D/'plan-maker.stdout').open('xb') as out, (D/'plan-maker.stderr').open('xb') as err:
    p = subprocess.run([sys.executable,str(D/'make_run_plan.py')],stdout=out,stderr=err,timeout=240)
write('plan-maker-result.json',dict(exit_code=p.returncode,seconds=time.monotonic()-start,
    prior_attempt='Foreground tool call exceeded its timeout without creating a plan; no guest started.'))
if p.returncode: sys.exit(p.returncode)
plan_sha = hashlib.sha256((D/'run-plan.json').read_bytes()).hexdigest()
plan = json.loads((D/'run-plan.json').read_text())
cmd = [sys.executable,str(D/'run_stock_capture.py'),'--plan-sha256',plan_sha]
with (D/'supervisor.stdout').open('xb') as out, (D/'supervisor.stderr').open('xb') as err:
    p = subprocess.Popen(cmd,stdout=out,stderr=err,stdin=subprocess.DEVNULL,start_new_session=True)
starttime = Path('/proc',str(p.pid),'stat').read_text().rsplit(')',1)[1].split()[19]
write('launch.json',dict(supervisor_pid=p.pid,supervisor_starttime=starttime,argv=cmd,
    plan_sha256=plan_sha,source_commit=plan['source_commit'],source_tree=plan['source_tree'],
    binary_sha256=plan['binary_sha256'],utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())))
print(json.dumps(dict(supervisor_pid=p.pid,plan_sha256=plan_sha)),flush=True)
