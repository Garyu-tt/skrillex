#!/usr/bin/env python3
"""Prepare one isolated expanded-initrd run, validate, then launch it once."""
from pathlib import Path
import base64,hashlib,json,os,shutil,subprocess,sys,time,traceback
D=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01')
CONTROL=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-rdssp-01')
started=time.monotonic()
def write(name,obj):
    with (D/name).open('x') as f:json.dump(obj,f,indent=2);f.write('\n')
try:
    available=int(next(x.split()[1] for x in Path('/proc/meminfo').read_text().splitlines() if x.startswith('MemAvailable:')))*1024
    disk_available=shutil.disk_usage(D).free
    assert available>=4*1024**3 and disk_available>=8*1024**3
    write('host-admission.json',{'utc':time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime()),'mem_available_bytes':available,'disk_available_bytes':disk_available,'required_mem_available_bytes':4*1024**3,'required_disk_available_bytes':8*1024**3,'new_guest_ram_bytes':1536*1024**2,'new_runner_address_space_limit_bytes':6*1024**3,'disk_copy_bytes':3221225472,'log_bound_each_bytes':256*1024**2,'capture_first_frames':120,'capture_frame_rgba_bytes':1280*720*4,'concurrent_control':str(CONTROL/'run-01'),'scope':'Hosted available-memory/disk snapshot; address-space bound is not a resident-memory guarantee; no physical admission or hardware action.'})
    package=(CONTROL/'runtime-package.tar.gz').read_bytes()
    assert hashlib.sha256(package).hexdigest()=='c59c6c79327f39a8a822eeef19dea6d0be0c7a419bb0d628ff08f6bf2d425cb1'
    with (D/'runtime-package.base64').open('xb') as f:f.write(base64.b64encode(package))
    with (D/'preparation.stdout').open('xb') as out,(D/'preparation.stderr').open('xb') as err:
        p=subprocess.run([sys.executable,str(D/'prepare_runtime.py')],stdout=out,stderr=err,timeout=600)
    write('preparation-result.json',{'exit_code':p.returncode,'seconds':time.monotonic()-started,'whole_guest_started':False})
    assert p.returncode==0,'runtime preparation failed; see saved logs'
    plan_sha=hashlib.sha256((D/'run-plan.json').read_bytes()).hexdigest()
    argv=[sys.executable,str(D/'launch_after_previous.py'),'--plan-sha256',plan_sha]
    with (D/'launcher.stdout').open('xb') as out,(D/'launcher.stderr').open('xb') as err:
        p=subprocess.run(argv,stdout=out,stderr=err,timeout=30)
    write('preparation-and-launch-result.json',{'argv':argv,'exit_code':p.returncode,'seconds':time.monotonic()-started,'plan_sha256':plan_sha,'initrd_container_transformed':True,'original_gzip_control_untouched':True})
    assert p.returncode==0,'launch failed; see saved logs'
except BaseException:
    with (D/'preparation-and-launch-traceback.txt').open('x') as f:f.write(traceback.format_exc())
    raise
