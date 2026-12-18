import os,json,base64,hashlib,subprocess,time
from pathlib import Path
base=Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492/p1-alpine-rep-ret-a6a743')
source=base/'source'
bundle=base/'source.bundle'
b=base64.b64decode((base/'source.bundle.b64').read_bytes())
assert hashlib.sha256(b).hexdigest()=='204e7bd38d86db1dc3b3db045dd1f7d92aa52158ec13f1ac1e3f427bc5d9188d'
bundle.write_bytes(b)
assert not source.exists()
subprocess.run(['git','clone','--shared','--no-checkout',str(base.parent/'p1-alpine-movd-a6a743/source'),str(source)],check=True)
subprocess.run(['git','-C',str(source),'fetch',str(bundle),'HEAD'],check=True)
subprocess.run(['git','-C',str(source),'checkout','--detach','80f7f74a66e60e5d82e129195f9e188bc940597c'],check=True)
def git(*args):return subprocess.check_output(['git','-C',str(source),*args],text=True).strip()
assert git('rev-parse','HEAD')=='80f7f74a66e60e5d82e129195f9e188bc940597c'
assert git('rev-parse','HEAD^{tree}')=='37ec5d123e6132574a85ab265f0514eec7c24e3e'
assert not git('status','--porcelain')
kernel=base.parent/'p0-tiny-linux-6.12.117'
sdk=Path('/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps')
env=os.environ.copy()
env['PATH']=':'.join([str(kernel/'bin'),str(kernel/'tools/usr/bin'),str(sdk/'usr/bin'),env.get('PATH','')])
env['LD_LIBRARY_PATH']=':'.join([str(kernel/'tools/usr/lib/x86_64-linux-gnu'),str(sdk/'usr/lib/x86_64-linux-gnu')])
names=['ld16-reference','x64-system-stack','x64-system-sse-move','x64-system-sse-move-default']
cmd=[str(kernel/'tools/usr/bin/make'),'-j2','CC='+str(kernel/'bin/cc'),'LDFLAGS=-static']+['build/'+n for n in names]
t=time.monotonic()
with (base/'build.log').open('wb') as log:r=subprocess.run(cmd,cwd=source,env=env,stdout=log,stderr=subprocess.STDOUT)
receipt={'source':git('rev-parse','HEAD'),'tree':git('rev-parse','HEAD^{tree}'),'physical_execution':False,'command':cmd,'exit_code':r.returncode,'seconds':round(time.monotonic()-t,6),'bundle_sha256':hashlib.sha256(b).hexdigest(),'artifacts':{},'tests':[]}
assert r.returncode==0
for name in names:
 b=(source/'build'/name).read_bytes()
 receipt['artifacts'][name]={'bytes':len(b),'sha256':hashlib.sha256(b).hexdigest()}
 if name!='ld16-reference':
  t=time.monotonic();r=subprocess.run([str(source/'build'/name)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,env=env)
  (base/(name+'.log')).write_bytes(r.stdout)
  receipt['tests'].append({'binary':name,'exit_code':r.returncode,'seconds':round(time.monotonic()-t,6),'log_sha256':hashlib.sha256(r.stdout).hexdigest()})
  assert r.returncode==0
assert not git('status','--porcelain')
(base/'build.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(json.dumps(receipt))
