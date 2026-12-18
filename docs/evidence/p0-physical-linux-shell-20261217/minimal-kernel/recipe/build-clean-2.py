#!/usr/bin/env python3
import hashlib,json,shutil,subprocess,time
from pathlib import Path
import configure
B=configure.BASE
original=json.loads((B/'evidence/build-final.json').read_text())
configure.OUT=B/'build-clean-2'
configure.OUT.mkdir()
shutil.copy2(B/'build-1/.config',configure.OUT/'.config')
configure.run(configure.make_args()+['olddefconfig'],'config-clean-2.log')
assert configure.sha(configure.OUT/'.config')==original['config_sha256']
start=time.time();record={'source':'Debian Linux6.12.117-1','config_sha256':configure.sha(configure.OUT/'.config'),'kernel_execution':False,'system_install':False,'command':configure.make_args()+['-j2','bzImage']}
with (B/'logs/build-clean-2.log').open('xb') as log:
 p=subprocess.run(record['command'],env=configure.environment(),stdout=log,stderr=subprocess.STDOUT)
record.update({'exit_code':p.returncode,'elapsed_seconds':round(time.time()-start,3),'status':'BUILD_ONLY_PASS' if p.returncode==0 else 'BUILD_FAILED','log_sha256':configure.sha(B/'logs/build-clean-2.log')})
if p.returncode==0:
 record['artifacts']={}
 for name in ('arch/x86/boot/bzImage','vmlinux','System.map','.config','include/generated/compile.h'):
  path=configure.OUT/name;record['artifacts'][name]={'bytes':path.stat().st_size,'sha256':configure.sha(path)}
 record['matches_delivered_candidate']={name:meta==original['artifacts'][name] for name,meta in record['artifacts'].items()}
 record['byte_reproduction_pass']=all(record['matches_delivered_candidate'].values())
(B/'evidence/build-clean-2.json').write_text(json.dumps(record,sort_keys=True,indent=2)+'\n')
print(json.dumps(record,indent=2),flush=True)
raise SystemExit(p.returncode)
