import pathlib,subprocess,json,time,hashlib,shlex,sys
r=pathlib.Path(sys.argv[1]);b=pathlib.Path(sys.argv[2]);q=pathlib.Path(sys.argv[3]);q.mkdir(exist_ok=False);records=[]
cc='/usr/bin/aarch64-linux-gnu-gcc';emu='/usr/bin/qemu-aarch64'
def run(name,args):
 start=time.monotonic();p=subprocess.run(args,cwd=r,capture_output=True)
 for k,data in [('stdout',p.stdout),('stderr',p.stderr)]: (q/(name+'.'+k)).write_bytes(data)
 records.append({'name':name,'argv':args,'returncode':p.returncode,'seconds':time.monotonic()-start,'stdout_sha256':hashlib.sha256(p.stdout).hexdigest(),'stderr_sha256':hashlib.sha256(p.stderr).hexdigest()})
 (q/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
 if p.returncode:raise RuntimeError(name+':'+p.stderr.decode()[-1500:])
 return p.stdout
def command(target):
 args=['make','-n','BUILD_DIR='+str(q/'build'),'CROSS_CC='+cc,'CFLAGS=-O2 -mcpu=cortex-a57 -mno-outline-atomics',str(q/'build/aarch64'/target)]
 lines=subprocess.run(args,cwd=r,capture_output=True,check=True).stdout.decode().splitlines();return shlex.split(lines[-1])
run('compiler-version',[cc,'--version']);run('qemu-version',[emu,'--version'])
for name in ['native_common_oracle','native_span_oracle']:
 run('compile-'+name,['cc','-O2','-Wall','-Wextra','-Werror',str(q.parent/(name+'.c')),'-o',str(q/name)])
 run('run-'+name,[str(q/name)])
for target in ['x64-fx-controls','x64-fx-controls-default','x64-system-sse-move','x64-system-sse-move-default']:
 a=command(target);a[-1]=str(q/target);run('compile-'+target,a);run('run-'+target,[emu,str(q/target)])
parity=[]
for file in ['x64_run.c','x64_lift.c']:
 outputs=[]
 for name,src in [('baseline',b/'source'/file),('candidate',r/'source'/file)]:
  dest=q/(name+'-'+file+'.o');run('object-'+name+'-'+file,[cc,'-Iinclude','-Isource','-O2','-mcpu=cortex-a57','-mno-outline-atomics','-std=c11','-Wall','-Wextra','-Werror','-c',str(src),'-o',str(dest)]);outputs.append(dest.read_bytes())
 assert outputs[0]==outputs[1],file
 parity.append({'file':file,'bytes':len(outputs[0]),'sha256':hashlib.sha256(outputs[0]).hexdigest()})
(q/'result.json').write_text(json.dumps({'pass':True,'commands':len(records),'default_objects':parity,'physical_execution':False},indent=2)+'\n');print('ARM FX TARGETED QUALIFICATION PASS',len(records))
