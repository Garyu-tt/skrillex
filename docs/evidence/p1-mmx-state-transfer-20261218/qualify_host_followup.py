import subprocess,pathlib,json,time,hashlib,os,shlex
r=pathlib.Path('/workspace/scratch/36b210e80f6e/skrillex-mmx-baseline');o=r.parent/'mmx-transfer-validation';q=o/'host-followup';q.mkdir(exist_ok=False);records=[]
def run(name,args,env=None):
 t=time.monotonic();p=subprocess.run(args,cwd=r,capture_output=True,env=env)
 for k,b in [('stdout',p.stdout),('stderr',p.stderr)]: (q/(name+'.'+k)).write_bytes(b)
 records.append({'name':name,'argv':args,'returncode':p.returncode,'seconds':time.monotonic()-t,'stdout_sha256':hashlib.sha256(p.stdout).hexdigest(),'stderr_sha256':hashlib.sha256(p.stderr).hexdigest()})
 (q/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
 if p.returncode:raise RuntimeError(name+':'+p.stderr.decode()[-1500:])
run('run-asan-no-lsan',[str(o/'host-final/asan')],env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1'))
parity=[]
for file in ['x64_run.c','x64_lift.c']:
 outputs=[]
 for name,src in [('baseline',o/'baseline/source'/file),('candidate',r/'source'/file)]:
  dest=q/(name+'-'+file+'.o');run('object-'+name+'-'+file,['cc','-Iinclude','-Isource','-O2','-std=c11','-Wall','-Wextra','-Werror','-c',str(src),'-o',str(dest)]);outputs.append(dest.read_bytes())
 assert outputs[0]==outputs[1],file
 parity.append({'file':file,'bytes':len(outputs[0]),'sha256':hashlib.sha256(outputs[0]).hexdigest()})
a=json.loads((o/'host-final/commands.json').read_text())[0]['argv'];a[a.index('tests/x64_system_mmx_transfer_regression.c')]=str(o/'lock_boundary.c');a[1:1]=['-Itests'];a[-1]=str(q/'lock-boundary');run('compile-lock',a);run('run-lock',[str(q/'lock-boundary')])
run('compile-frstor-native',['cc','-O2','-Wall','-Wextra','-Werror',str(o/'fnsave_tag_oracle.c'),'-o',str(q/'frstor-native')]);run('run-frstor-native',[str(q/'frstor-native')])
freeze=json.loads((o/'source-freeze.json').read_text())
for file,expected in freeze['files'].items():assert hashlib.sha256((r/file).read_bytes()).hexdigest()==expected,file
(q/'result.json').write_text(json.dumps({'pass':True,'source_freeze':freeze,'commands':len(records),'default_objects':parity,'asan_leak_detection':False,'lsan_limitation':'Original detect_leaks=1 run failed in LeakSanitizer because environment is under ptrace; original failure preserved. ASan/UBSan rerun uses exact same binary.'},indent=2)+'\n');print('HOST FOLLOWUP PASS',len(records))
