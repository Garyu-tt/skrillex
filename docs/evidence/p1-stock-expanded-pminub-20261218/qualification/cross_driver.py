#!/usr/bin/env python3
import pathlib,subprocess,json,time,gzip,base64,hashlib,sys
p=pathlib.Path(__file__).resolve().parent
base=p.parent/'p1-integrated-runtime-proshka-20261218-v3/source'
source=p/'source';records=[]
def run(name,args,cwd=p):
 start=time.time();r=subprocess.run(args,cwd=cwd,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
 (p/(name+'.stdout')).write_bytes(r.stdout);(p/(name+'.stderr')).write_bytes(r.stderr)
 records.append({'name':name,'args':list(map(str,args)),'cwd':str(cwd),'exit':r.returncode,'seconds':time.time()-start})
 (p/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
 if r.returncode:raise RuntimeError(name)
 return r.stdout
try:
 assert not source.exists()
 run('clone',['git','clone','--no-hardlinks','--no-checkout',str(base),str(source)])
 run('checkout',['git','checkout','--detach','f393c2468a791dbaf3c8d740eebcc2539623e246'],source)
 data=gzip.decompress(base64.b64decode((p/'patch.gz.b64').read_bytes()))
 assert hashlib.sha256(data).hexdigest()=='58ae87f89181f33db6cfeda6f594edc8b5b5e69f5d65eb32436059988d16b795'
 (p/'production-and-tests.patch').write_bytes(data)
 run('apply',['git','apply',str(p/'production-and-tests.patch')],source)
 run('source-head',['git','rev-parse','HEAD','HEAD^{tree}'],source)
 run('cc-version',['/usr/bin/aarch64-linux-gnu-gcc','--version'])
 run('qemu-version',['/usr/bin/qemu-aarch64','--version'])
 run('build',['make','-j2','CROSS_CC=/usr/bin/aarch64-linux-gnu-gcc','BUILD_DIR=../build','../build/aarch64/x64-pminub','../build/aarch64/x64-pminub-default'],source)
 for name in ['x64-pminub','x64-pminub-default']:
  run(name,['/usr/bin/qemu-aarch64',str(p/'build/aarch64'/name)])
 files={}
 for f in [source/'source/x64_lift.c',source/'source/x64_lift_internal.h',source/'source/x64_run.c',source/'tests/x64_pminub_regression.c',source/'tests/fixtures/p1_ubuntu_pminub.h',p/'build/aarch64/x64-pminub',p/'build/aarch64/x64-pminub-default']:
  b=f.read_bytes();files[str(f.relative_to(p))]={'bytes':len(b),'sha256':hashlib.sha256(b).hexdigest()}
 (p/'result.json').write_text(json.dumps({'status':'PASS','commands':records,'files':files},indent=2)+'\n')
 print('PMINUB AArch64 USIR/native/default qualification PASS',flush=True)
except Exception as e:
 (p/'failure.json').write_text(json.dumps({'error':str(e),'commands':records},indent=2)+'\n');raise
