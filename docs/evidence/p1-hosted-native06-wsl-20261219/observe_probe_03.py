#!/usr/bin/env python3
"""Read bounded hosted tails and exact process identities; no guest inputs."""
import json,os,pathlib,re,time
D=pathlib.Path(__file__).resolve().parent;R=D/'run-03'
def tail(path,n):
    with path.open('rb') as f:f.seek(max(0,path.stat().st_size-n));return f.read().decode(errors='replace')
def proc(identity):
    pid=identity.get('pid',identity.get('supervisor_pid'));p=pathlib.Path('/proc')/str(pid)
    try:
        s=(p/'stat').read_text();start=s[s.rfind(')')+2:].split()[19]
        cmd=(p/'cmdline').read_bytes().rstrip(b'\0').split(b'\0')
        return dict(pid=pid,starttime=start,identity_matches=start==identity.get('starttime',identity.get('supervisor_starttime')),
                    cmdline=[x.decode(errors='replace') for x in cmd],exe=os.readlink(p/'exe'))
    except FileNotFoundError:return dict(pid=pid,alive=False)
progress=json.loads((R/'progress.json').read_text()) if (R/'progress.json').exists() else {}
record=dict(utc=time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),finished=(R/'result.json').exists(),progress=progress)
for label,path in (('supervisor',D/'launch-03.json'),('runner',R/'runner-identity.json')):
    if path.exists():record[label]=proc(json.loads(path.read_text()))
if (R/'runner.log').exists():
    lines=tail(R/'runner.log',16000).splitlines()
    samples=[m.groups() for l in lines if (m:=re.search(r'progress retired=(\d+) calls=(\d+) rip=([0-9a-f]+)',l))]
    if samples:
        retired,calls,rip=samples[-1];record.update(retired=int(retired),calls=int(calls),rip=rip)
    record['runner_tail']='\n'.join(lines[-8:])
if (R/'serial.log').exists():record['serial_tail']='\n'.join(tail(R/'serial.log',2500).splitlines()[-12:])
if record['finished']:
    result=json.loads((R/'result.json').read_text())
    record['result']={k:result.get(k) for k in ('exit_code','stop_reason','elapsed_seconds','observed_markers','source_disk_unchanged','compressed_base_unchanged')}
(D/'latest-monitor-03.json.partial').write_text(json.dumps(record,indent=2)+'\n');os.replace(D/'latest-monitor-03.json.partial',D/'latest-monitor-03.json')
with (D/'observations-03.jsonl').open('a') as f:f.write(json.dumps(record,separators=(',',':'))+'\n')
print(json.dumps(record,separators=(',',':')))
