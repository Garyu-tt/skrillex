#!/usr/bin/env python3
"""Launch this exact prepared plan only after the preceding runner ended."""
from pathlib import Path
import argparse, subprocess, json, hashlib, time, sys
D = Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01')
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--plan-sha256',required=True)
a = p.parse_args()
digest = hashlib.sha256((D/'run-plan.json').read_bytes()).hexdigest()
assert digest == a.plan_sha256
assert not (D/'run-01').exists() and not (D/'launch.json').exists()
plan = json.loads((D/'run-plan.json').read_text())
previous = Path(plan['previous_run']['directory'])
r = json.loads((previous/'result.json').read_text())
assert r['status'] == 'FINISHED_NOT_P1_ACCEPTANCE'
assert r['source_commit'] == plan['previous_run']['source_commit']
assert r['plan_sha256'] == plan['previous_run']['plan_sha256']
identity = json.loads((previous/'runner-identity.json').read_text())
try:
    start = Path('/proc',str(identity['pid']),'stat').read_text().rsplit(')',1)[1].split()[19]
    assert start != identity['starttime'], 'Preceding runner is still alive'
except (FileNotFoundError,ProcessLookupError):
    pass
assert json.loads((D/'validation-result.json').read_text())['exit_code'] == 0
cmd = [sys.executable,str(D/'run_stock_capture.py'),'--plan-sha256',digest]
with (D/'supervisor.stdout').open('xb') as out, (D/'supervisor.stderr').open('xb') as err:
    process = subprocess.Popen(cmd,stdout=out,stderr=err,stdin=subprocess.DEVNULL,start_new_session=True)
start = Path('/proc',str(process.pid),'stat').read_text().rsplit(')',1)[1].split()[19]
record = dict(supervisor_pid=process.pid,supervisor_starttime=start,argv=cmd,
    plan_sha256=digest,source_commit=plan['source_commit'],source_tree=plan['source_tree'],
    binary_sha256=plan['binary_sha256'],utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),
    preceding_result_sha256=hashlib.sha256((previous/'result.json').read_bytes()).hexdigest())
with (D/'launch.json').open('x') as f: json.dump(record,f,indent=2);f.write('\n')
print(json.dumps(record),flush=True)
