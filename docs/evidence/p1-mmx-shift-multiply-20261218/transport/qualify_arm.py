#!/usr/bin/env python3
import pathlib,subprocess,json,time,hashlib,sys
r=pathlib.Path(sys.argv[1]);b=pathlib.Path(sys.argv[2]);q=pathlib.Path(sys.argv[3]);q.mkdir(exist_ok=False);records=[]
cc='/usr/bin/aarch64-linux-gnu-gcc';cxx='/usr/bin/aarch64-linux-gnu-g++';emu='/usr/bin/qemu-aarch64'
def require(ok,message):
 if not ok:raise RuntimeError(message)
def run(name,args,cwd=None):
 start=time.monotonic();p=subprocess.run(args,cwd=cwd or r,capture_output=True)
 for kind,data in [('stdout',p.stdout),('stderr',p.stderr)]: (q/(name+'.'+kind)).write_bytes(data)
 records.append({'name':name,'argv':args,'returncode':p.returncode,'seconds':time.monotonic()-start,'stdout_sha256':hashlib.sha256(p.stdout).hexdigest(),'stderr_sha256':hashlib.sha256(p.stderr).hexdigest()})
 (q/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
 require(p.returncode==0,name+':'+p.stderr.decode(errors='replace')[-1500:]);return p.stdout.decode(errors='replace')
run('host-compiler-version',['cc','--version']);run('arm-compiler-version',[cc,'--version']);run('arm-cxx-version',[cxx,'--version']);run('qemu-version',[emu,'--version'])
run('vendor-verification',[sys.executable,'-O','tools/verify_softfloat_vendor.py'])
host=q/'host-build';native=host/'x64-mmx-shift-multiply'
run('build-native-oracle',['make','-j2','BUILD_DIR='+str(host),'CFLAGS=-O2',str(native)])
native_output=run('run-native-oracle',[str(native)])
require('native=1912320 immediate-native=557056' in native_output and '308 probes (297 tail, 11 head)' in native_output and '128 probes' in native_output,'native oracle evidence')
arm=q/'arm-build';targets=['x64-mmx-shift-multiply','x64-mmx-shift-multiply-default','x64-mmx-shift-multiply-sse','x64-system-sse-move','x64-sse-softfloat','x64-mmx-alu','x64-mmx-compare-pack']
run('build-arm-targets',['make','-j2','BUILD_DIR='+str(arm),'CROSS_CC='+cc,'CROSS_CXX='+cxx,'CFLAGS=-O2 -mcpu=cortex-a57 -mno-outline-atomics','CXXFLAGS=-O2 -mcpu=cortex-a57 -mno-outline-atomics',*[str(arm/'aarch64'/t) for t in targets]])
outputs={}
for target in targets:
 extra=['7f2c6d44b4a39dfc422668fd6d3a5034223ffd7cce45df6cc8c84fb220b2230e'] if target=='x64-sse-softfloat' else []
 outputs[target]=run('run-'+target,[emu,'-cpu','cortex-a57',str(arm/'aarch64'/target),*extra])
for target in ['x64-mmx-shift-multiply','x64-mmx-shift-multiply-sse']:
 require('guest reference PASS cases=49042' in outputs[target] and 'guest native PASS cases=49042' in outputs[target] and 'e87570f9a20413dc83383692d58e9d04bcef1dc9f3ec8e71be2a1b49f6d60b11' in outputs[target],target+' corpus/native controls')
require('PASS (native AArch64)' in outputs['x64-system-sse-move'],'related SSE AArch64 native mode')
require('guest native PASS cases=19944' in outputs['x64-mmx-alu'],'previous MMX ALU AArch64 native')
require('guest native PASS cases=16890' in outputs['x64-mmx-compare-pack'],'previous compare AArch64 native')
require('"mode":"native"' in outputs['x64-sse-softfloat'] and '"total_cases":32513' in outputs['x64-sse-softfloat'],'masked SSE AArch64 native')
parity=[]
for file in ['x64_run.c','x64_lift.c']:
 blobs=[]
 for name,src in [('baseline',b),('candidate',r)]:
  dest=q/(name+'-'+file+'.o');run('object-'+name+'-'+file,[cc,'-I'+str(src/'include'),'-I'+str(src/'source'),'-O2','-mcpu=cortex-a57','-mno-outline-atomics','-std=c11','-Wall','-Wextra','-Werror','-c',str(src/'source'/file),'-o',str(dest)]);blobs.append(dest.read_bytes())
 require(blobs[0]==blobs[1],file+' default object identity')
 parity.append({'file':file,'bytes':len(blobs[0]),'sha256':hashlib.sha256(blobs[0]).hexdigest()})
(q/'result.json').write_text(json.dumps({'pass':True,'commands':len(records),'default_objects':parity,'qemu_cpu':'cortex-a57','physical_execution':False},indent=2)+'\n');print('ARM MMX SHIFT/MULTIPLY QUALIFICATION PASS',len(records))
