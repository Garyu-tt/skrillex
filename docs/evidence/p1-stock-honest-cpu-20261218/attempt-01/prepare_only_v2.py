#!/usr/bin/env python3
"""Pin and validate the next plan; do not start a guest."""
from pathlib import Path
import subprocess, json, hashlib, time, sys
D = Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-baseline-honest-01')
def write(name,obj):
    with (D/name).open('x') as f: json.dump(obj,f,indent=2);f.write('\n')
start = time.monotonic()
with (D/'plan-maker-v2.stdout').open('xb') as out, (D/'plan-maker-v2.stderr').open('xb') as err:
    p = subprocess.run([sys.executable,str(D/'make_run_plan_v2.py')],stdout=out,stderr=err,timeout=240)
write('plan-maker-result-v2.json',dict(exit_code=p.returncode,seconds=time.monotonic()-start,
    whole_guest_started=False))
if p.returncode: sys.exit(p.returncode)
plan_sha = hashlib.sha256((D/'run-plan-v2.json').read_bytes()).hexdigest()
cmd = [sys.executable,str(D/'run_stock_capture_v2.py'),'--plan-sha256',plan_sha,'--validate-only']
start = time.monotonic()
with (D/'validation-v2.stdout').open('xb') as out, (D/'validation-v2.stderr').open('xb') as err:
    p = subprocess.run(cmd,stdout=out,stderr=err,timeout=240)
write('validation-result-v2.json',dict(argv=cmd,exit_code=p.returncode,
    seconds=time.monotonic()-start,whole_guest_started=False,plan_sha256=plan_sha,
    run_directory_exists=(D/'run-01').exists()))
assert not (D/'run-01').exists()
if p.returncode: sys.exit(p.returncode)
print(json.dumps(dict(plan_sha256=plan_sha,whole_guest_started=False)),flush=True)
