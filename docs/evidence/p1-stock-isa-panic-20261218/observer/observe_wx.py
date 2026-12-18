#!/usr/bin/env python3
"""Bounded read-only comparison of two owned runs; no signals or guest reads."""
from pathlib import Path
import hashlib,json,os,re,time
D=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-wx-observation-01')
RUNS={'original':Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-rdssp-01'),
      'expanded':Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01')}
out=D/'trace-01';out.mkdir(mode=0o700)
sha=lambda b:hashlib.sha256(b).hexdigest()
def snapshot(index,reason):
    dest=out/('sample-%04d'%index);dest.mkdir()
    record={'utc':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),'reason':reason,'runs':{}}
    for label,base in RUNS.items():
        run=base/'run-01';plan=json.loads((base/'run-plan.json').read_text());identity=json.loads((run/'runner-identity.json').read_text())
        item={'runner_identity':identity,'plan_sha256':sha((base/'run-plan.json').read_bytes()),'source_commit':plan['source_commit'],'source_tree':plan['source_tree'],'binary_sha256':plan['binary_sha256'],'initrd':plan['argv'][2],'windows':{}}
        try:
            state=Path('/proc/%s/stat'%identity['pid']).read_text();tail=state.rsplit(')',1)[1].split()
            item['same_process_identity']=tail[19]==identity['starttime'];item['process_state']=tail[0]
            status=Path('/proc/%s/status'%identity['pid']).read_text()
            item['host_memory_status']=[x for x in status.splitlines() if x.startswith(('VmRSS:','VmSwap:','Threads:'))]
        except FileNotFoundError:item['same_process_identity']=False
        for name in ['runner.log','serial.log']:
            p=run/name;before=p.stat();start=max(0,before.st_size-1024**2)
            with p.open('rb') as f:f.seek(start);b=f.read(before.st_size-start)
            assert len(b)==before.st_size-start
            with p.open('rb') as f:f.seek(start);assert f.read(len(b))==b,'append-only log prefix changed'
            filename=label+'-'+name;(dest/filename).write_bytes(b)
            item['windows'][name]={'source_offset':start,'source_bytes_before':before.st_size,'source_bytes_after':p.stat().st_size,'captured_bytes':len(b),'sha256':sha(b),'file':filename}
            text=b.decode(errors='replace')
            if name=='runner.log':
                lines=text.splitlines();item['progress_tail']=[x for x in lines if x.startswith('progress retired=')][-16:]
                item['stop_lines']=[x for x in lines if x.startswith('stop=') or x.startswith('guest-code-fingerprint ')]
            else:
                item['warnings']=[x for x in text.splitlines() if 'watchdog:' in x or 'Kernel panic' in x or 'BUG:' in x]
                item['init_markers']=[x for x in text.splitlines() if any(token in x for token in ['Run /init','Run /sbin/init','Checked W+X','W+X pages found','systemd[1]'])]
        if (run/'progress.json').exists():item['supervisor_progress']=json.loads((run/'progress.json').read_text())
        item['final_result_present']=(run/'result.json').exists()
        if item['final_result_present']:
            b=(run/'result.json').read_bytes();(dest/(label+'-result.json')).write_bytes(b);item['result_sha256']=sha(b)
        record['runs'][label]=item
    b=(json.dumps(record,indent=2)+'\n').encode();(dest/'observation.json').write_bytes(b)
    (out/'latest.json').write_text(json.dumps({'sample':dest.name,'utc':record['utc'],'sha256':sha(b),'runs':{label:{k:v for k,v in item.items() if k in ['same_process_identity','final_result_present','progress_tail','warnings','init_markers','stop_lines']} for label,item in record['runs'].items()}},indent=2)+'\n')
    return any(item['stop_lines'] or item['final_result_present'] for item in record['runs'].values())
started=time.monotonic()
for i in range(11):
    if snapshot(i,'periodic60s'):break
    if i==10:break
    deadline=started+(i+1)*60
    while time.monotonic()<deadline:
        if any((base/'run-01/result.json').exists() for base in RUNS.values()):
            snapshot(i+100,'final-result-observed');raise SystemExit(0)
        time.sleep(min(2,max(0,deadline-time.monotonic())))
(out/'completed.json').write_text(json.dumps({'elapsed_seconds':time.monotonic()-started,'last_periodic_sample':i,'utc':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),'read_only':True,'signals_sent':[]},indent=2)+'\n')
