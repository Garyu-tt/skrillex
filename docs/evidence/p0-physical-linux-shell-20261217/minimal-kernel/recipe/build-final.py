#!/usr/bin/env python3
import hashlib,json,os,subprocess,time
from pathlib import Path
import configure
B=configure.BASE
start=time.time();record={'source':'Debian Linux6.12.117-1','config_sha256':configure.sha(configure.OUT/'.config'),'kernel_execution':False,'system_install':False,'command':configure.make_args()+['-j2','bzImage']}
with (B/'logs/build-final.log').open('xb') as log:
 p=subprocess.run(record['command'],env=configure.environment(),stdout=log,stderr=subprocess.STDOUT)
record.update({'exit_code':p.returncode,'elapsed_seconds':round(time.time()-start,3),'status':'BUILD_ONLY_PASS' if p.returncode==0 else 'BUILD_FAILED','log_sha256':configure.sha(B/'logs/build-final.log')})
if p.returncode==0:
 record['artifacts']={}
 for name in ('arch/x86/boot/bzImage','vmlinux','System.map','.config','include/generated/compile.h'):
  path=configure.OUT/name;record['artifacts'][name]={'bytes':path.stat().st_size,'sha256':configure.sha(path)}
(B/'evidence/build-final.json').write_text(json.dumps(record,sort_keys=True,indent=2)+'\n')
print(json.dumps(record,indent=2),flush=True)
raise SystemExit(p.returncode)
