import base64,hashlib,subprocess as s,json,time
from pathlib import Path
base=Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0')
task=base/'p1-alpine-movaps-a6a743'
commit='12c7a275390532962ce67cfb9d9f23323a147872'
tree='29ffce86a9e858b3d9eb9bb30f0de04233fb0e30'
label='12c7a27-p1-a6a743'
b=base64.b64decode((task/'source.bundle.b64').read_bytes())
assert hashlib.sha256(b).hexdigest()=='fe00006536e7442ebbeb63f5a2251295d5eddfb44559250d65b4cfe1e9318fab'
bundle=task/'source.bundle';bundle.write_bytes(b)
prior=base/'p1-cpu-a6a743/source-v2.bundle'
assert hashlib.sha256(prior.read_bytes()).hexdigest()=='2749c41f6b927a0b946730044076806147e5684d9b740534e027ee61006507eb'
old=base.parent/'skrillex';own=Path('/tmp/skrillex-p1-alpine-movaps-source-a6a743')
def git(p,*a):return s.check_output(['git','-C',str(p),*a],text=True).strip()
before={'head':git(old,'rev-parse','HEAD'),'status':git(old,'status','--porcelain')}
s.run(['git','clone','--shared','--no-checkout',str(old),str(own)],check=True)
middle=base/'p1-movhlps-a6a743/source.bundle'
assert hashlib.sha256(middle.read_bytes()).hexdigest()=='cfe9fe142400d7b755b5ca95a9684c0022ea0b9b6a22596e05ce1a8af53496cf'
vector=base/'p1-alpine-vector-a6a743/source.bundle'
assert hashlib.sha256(vector.read_bytes()).hexdigest()=='3061583c28d4ec4c48c733dc42e57375601ee1812a3feff8df34c6f4c540f7cb'
movd=base/'p1-alpine-movd-a6a743/source.bundle'
assert hashlib.sha256(movd.read_bytes()).hexdigest()=='7df64f769e403e829a2b1f000eefd1f988e534a1640de2c7c542ed0dd4ba3e76'
repret=base/'p1-alpine-rep-ret-a6a743/source.bundle'
assert hashlib.sha256(repret.read_bytes()).hexdigest()=='204e7bd38d86db1dc3b3db045dd1f7d92aa52158ec13f1ac1e3f427bc5d9188d'
for path in [prior,middle,vector,movd,repret,bundle]:s.run(['git','-C',str(own),'fetch',str(path),'HEAD'],check=True)
s.run(['git','-C',str(own),'checkout','--detach',commit],check=True)
assert git(own,'rev-parse','HEAD')==commit and git(own,'rev-parse','HEAD^{tree}')==tree
assert not git(own,'status','--porcelain')
helper=task/'build_runtime.py';text=(base/'build_runtime.py').read_text()
assert "src=base.parent/'skrillex'" in text
helper.write_text(text.replace("src=base.parent/'skrillex'","src=pathlib.Path("+repr(str(own))+")"))
out=base/('runtime-'+label);out.mkdir(exist_ok=False)
s.run(['python3',str(helper),'--source',commit,'--label',label,'--build'],check=True,timeout=90)
work=Path('/tmp/skrillex-p0-runtime-'+label+'-cab492')
names=['x64-system-sse-move','x64-system-sse-move-default']
cmd=['make','-j2','CROSS_CC=aarch64-linux-gnu-gcc']+['build/aarch64/'+n for n in names]
t=time.monotonic()
with (out/'native-tests-build.log').open('xb') as f:r=s.run(cmd,cwd=work,stdout=f,stderr=s.STDOUT,timeout=90)
r.check_returncode();results=[]
for n in names:
 binary=work/'build/aarch64'/n
 r=s.run(['qemu-aarch64','-cpu','cortex-a57',str(binary)],capture_output=True,timeout=45)
 (out/(n+'.log')).write_bytes(r.stdout+r.stderr)
 results.append({'binary':n,'sha256':hashlib.sha256(binary.read_bytes()).hexdigest(),'exit_code':r.returncode,'output':(r.stdout+r.stderr).decode()})
after={'head':git(old,'rev-parse','HEAD'),'status':git(old,'status','--porcelain')}
assert before==after
receipt={'source':commit,'tree':tree,'command':cmd,'seconds':round(time.monotonic()-t,3),'tests':results,'original_checkout_unchanged':True}
(out/'native-tests.json').write_text(json.dumps(receipt,indent=2)+'\n')
(task/'source-import.json').write_text(json.dumps({'commit':commit,'tree':tree,'original_unchanged':True,'original_head':before['head']},indent=2)+'\n')
print(json.dumps(receipt));assert all(r['exit_code']==0 for r in results)

