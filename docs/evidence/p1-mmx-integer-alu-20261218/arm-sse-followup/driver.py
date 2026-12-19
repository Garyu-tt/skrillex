#!/usr/bin/env python3
import pathlib,subprocess,json,hashlib,base64,tarfile,io,sys,time,traceback,contextlib,resource,shutil,shlex
D=pathlib.Path(__file__).resolve().parent
FROZEN=D.parent/'p1-mmx-alu-proshka-20261218-v1/source'
EXPECTED='d718cf80c93d4d8355c44608c2b2f469e9fa191c90830a33fdb0b7119fe713f1'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
def sha(b):return hashlib.sha256(b).hexdigest()
def main():
 start=time.monotonic();data=base64.b64decode((D/'payload.b64').read_bytes(),validate=True);assert sha(data)==EXPECTED
 with tarfile.open(fileobj=io.BytesIO(data),mode='r:gz') as archive:
  members=archive.getmembers();assert {m.name for m in members}=={'fixture.patch','manifest.json'} and len(members)==2
  for m in members:
   assert m.isfile() and m.size<500000
   with (D/m.name).open('xb') as f:f.write(archive.extractfile(m).read())
 manifest=json.loads((D/'manifest.json').read_text());assert sha((D/'fixture.patch').read_bytes())==manifest['fixture_patch_sha256']
 required=dict(manifest['original_source_hashes']);required[manifest['fixture']]=manifest['fixture_before_sha256']
 before={name:sha((FROZEN/name).read_bytes()) for name in required};assert before==required
 source=D/'source';source.mkdir(exist_ok=False)
 for name in ['source','include','tests']:shutil.copytree(FROZEN/name,source/name)
 shutil.copy2(FROZEN/'Makefile',source/'Makefile')
 subprocess.run(['git','apply',str(D/'fixture.patch')],cwd=source,check=True)
 assert sha((source/manifest['fixture']).read_bytes())==manifest['fixture_after_sha256']
 for name,digest in manifest['original_source_hashes'].items():assert sha((source/name).read_bytes())==digest,name
 q=D/'qualification-01';q.mkdir(exist_ok=False);records=[]
 def run(name,args):
  at=time.monotonic();p=subprocess.run(args,cwd=source,capture_output=True)
  for ext,data in [('stdout',p.stdout),('stderr',p.stderr)]:(q/(name+'.'+ext)).write_bytes(data)
  records.append({'name':name,'argv':args,'returncode':p.returncode,'seconds':time.monotonic()-at,'stdout_sha256':sha(p.stdout),'stderr_sha256':sha(p.stderr)})
  (q/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
  if p.returncode:raise RuntimeError(name+':'+p.stderr.decode()[-1500:])
 for target in ['x64-system-sse-move','x64-system-sse-move-default']:
  args=['make','-n','BUILD_DIR='+str(q/'dry'),'CROSS_CC=/usr/bin/aarch64-linux-gnu-gcc','CFLAGS=-O2 -mcpu=cortex-a57 -mno-outline-atomics',str(q/'dry/aarch64'/target)]
  lines=subprocess.check_output(args,cwd=source,text=True).splitlines();cmd=shlex.split(lines[-1]);cmd[-1]=str(q/target)
  run('compile-'+target,cmd);run('run-'+target,['/usr/bin/qemu-aarch64',str(q/target)])
 after={name:sha((FROZEN/name).read_bytes()) for name in required};assert before==after
 receipt={'schema':'mmx-alu-sse-wsl-driver-v1','pass':True,'commands':len(records),'elapsed_seconds':time.monotonic()-start,'frozen_before':before,'frozen_after':after,'fixture_after_sha256':manifest['fixture_after_sha256'],'physical_execution':False}
 (D/'driver-result.json').write_text(json.dumps(receipt,indent=2)+'\n');print(json.dumps(receipt),flush=True)
 return 0
with (D/'driver.stdout').open('x') as out,(D/'driver.stderr').open('x') as err,contextlib.redirect_stdout(out),contextlib.redirect_stderr(err):
 try:status=main()
 except BaseException as e:
  traceback.print_exc();(D/'driver-error.json').write_text(json.dumps({'error':repr(e),'physical_execution':False})+'\n');status=1
sys.exit(status)
