import os,json,base64,hashlib,subprocess,time
from pathlib import Path
base=Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492/p1-alpine-movd-a6a743')
source=base/'source'
bundle=base/'source.bundle'
b=base64.b64decode((base/'source.bundle.b64').read_bytes())
assert hashlib.sha256(b).hexdigest()=='7df64f769e403e829a2b1f000eefd1f988e534a1640de2c7c542ed0dd4ba3e76'
bundle.write_bytes(b)
assert not source.exists()
subprocess.run(['git','clone','--shared','--no-checkout',str(base.parent/'p1-alpine-vector-a6a743/source'),str(source)],check=True)
subprocess.run(['git','-C',str(source),'fetch',str(bundle),'HEAD'],check=True)
subprocess.run(['git','-C',str(source),'checkout','--detach','dd695d8ac60fc93ca94a46e33f37c0f932e13420'],check=True)
def git(*args):return subprocess.check_output(['git','-C',str(source),*args],text=True).strip()
assert git('rev-parse','HEAD')=='dd695d8ac60fc93ca94a46e33f37c0f932e13420'
assert git('rev-parse','HEAD^{tree}')=='3c2b0529cac1fe59c143c6001c822b3bfd472ecb'
assert not git('status','--porcelain')
kernel=base.parent/'p0-tiny-linux-6.12.117'
sdk=Path('/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps')
env=os.environ.copy()
env['PATH']=':'.join([str(kernel/'bin'),str(kernel/'tools/usr/bin'),str(sdk/'usr/bin'),env.get('PATH','')])
env['LD_LIBRARY_PATH']=':'.join([str(kernel/'tools/usr/lib/x86_64-linux-gnu'),str(sdk/'usr/lib/x86_64-linux-gnu')])
cmd=[str(kernel/'tools/usr/bin/make'),'-j2','CC='+str(kernel/'bin/cc'),'LDFLAGS=-static','build/ld16-reference','build/x64-system-sse-move','build/x64-system-sse-move-default']
t=time.monotonic()
with (base/'build.log').open('wb') as log:r=subprocess.run(cmd,cwd=source,env=env,stdout=log,stderr=subprocess.STDOUT)
receipt={'source':git('rev-parse','HEAD'),'tree':git('rev-parse','HEAD^{tree}'),'physical_execution':False,'command':cmd,'exit_code':r.returncode,'seconds':round(time.monotonic()-t,6),'bundle_sha256':hashlib.sha256(b).hexdigest(),'artifacts':{},'tests':[]}
assert r.returncode==0
for name in ['ld16-reference','x64-system-sse-move','x64-system-sse-move-default']:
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
