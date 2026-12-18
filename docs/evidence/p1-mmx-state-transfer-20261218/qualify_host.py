import subprocess, pathlib, json, time, hashlib, shlex, os
r=pathlib.Path('/workspace/scratch/36b210e80f6e/skrillex-mmx-baseline')
o=r.parent/'mmx-transfer-validation'
q=o/'host-final';q.mkdir(exist_ok=False)
records=[]
def run(name,args,allowed=(0,),env=None):
 t=time.monotonic();p=subprocess.run(args,cwd=r,capture_output=True,env=env)
 for k,b in [('stdout',p.stdout),('stderr',p.stderr)]: (q/(name+'.'+k)).write_bytes(b)
 records.append({'name':name,'argv':args,'returncode':p.returncode,'seconds':time.monotonic()-t,'stdout_sha256':hashlib.sha256(p.stdout).hexdigest(),'stderr_sha256':hashlib.sha256(p.stderr).hexdigest()})
 (q/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
 if p.returncode not in allowed: raise RuntimeError(name+':'+p.stderr.decode()[-1500:])
 return p
def command(target):
 raw=subprocess.run(['make','-n','BUILD_DIR='+str(q/'dry'),str(q/'dry'/target)],cwd=r,capture_output=True,check=True).stdout.decode().splitlines()[-1]
 return shlex.split(raw)
try:
 base=command('x64-system-mmx-transfer')
 for name,source in [('candidate',None),('baseline',o/'baseline/source')]:
  a=base[:];a[-1]=str(q/name)
  if source:
   for file in ['x64_run.c','x64_lift.c']:a[a.index('source/'+file)]=str(source/file)
   a.insert(1,'-Isource')
  run('compile-'+name,a)
  run('run-'+name,[str(q/name)],allowed=(0,) if name=='candidate' else (-6,))
 a=command('x64-system-mmx-transfer-default');a[-1]=str(q/'default')
 run('compile-default',a);run('run-default',[str(q/'default')])
 for name,source in [('legacy-after',None),('legacy-before',o/'baseline/source')]:
  a=base[:];a[a.index('tests/x64_system_mmx_transfer_regression.c')]=str(o/'legacy_context_only.c');a[-1]=str(q/name);a[1:1]=['-Itests','-Isource']
  if source:
   for file in ['x64_run.c','x64_lift.c']:a[a.index('source/'+file)]=str(source/file)
  run('compile-'+name,a);run('run-'+name,[str(q/name)],allowed=(0,) if name=='legacy-after' else (-6,))
 a=base[:];a[a.index('-O2')]='-O1';a[1:1]=['-g','-fsanitize=address,undefined','-fno-omit-frame-pointer'];a[-1]=str(q/'asan')
 run('compile-asan',a);run('run-asan',[str(q/'asan')],env=dict(os.environ,ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1'))
 parity=[]
 for file in ['x64_run.c','x64_lift.c']:
  outputs=[]
  for name,src in [('baseline',o/'baseline/source'/file),('candidate',r/'source'/file)]:
   dest=q/(name+'-'+file+'.o');run('object-'+name+'-'+file,['cc','-Iinclude','-Isource','-O2','-std=c11','-Wall','-Wextra','-Werror','-c',str(src),'-o',str(dest)]);outputs.append(dest.read_bytes())
  assert outputs[0]==outputs[1],file
  parity.append({'file':file,'bytes':len(outputs[0]),'sha256':hashlib.sha256(outputs[0]).hexdigest()})
 freeze=json.loads((o/'source-freeze.json').read_text())
 for file,expected in freeze['files'].items():assert hashlib.sha256((r/file).read_bytes()).hexdigest()==expected,file
 (q/'result.json').write_text(json.dumps({'pass':True,'source_freeze':freeze,'commands':len(records),'default_objects':parity,'expected_negative_controls':['baseline','legacy-before'],'asan_leak_detection':True},indent=2)+'\n')
 print('HOST QUALIFICATION PASS',len(records))
except Exception as e:
 (q/'failure.json').write_text(json.dumps({'error':str(e)},indent=2)+'\n');raise
