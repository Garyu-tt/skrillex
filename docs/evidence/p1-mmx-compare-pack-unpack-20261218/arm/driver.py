#!/usr/bin/env python3
import pathlib,subprocess,json,hashlib,base64,tarfile,io,sys,time,traceback,contextlib,resource,shutil,platform
D=pathlib.Path(__file__).resolve().parent
DONOR=D.parent/'p1-mmx-alu-sse-proshka-20261218-v1/source'
EXPECTED='688041b8c14fe43136f2bd600e3658b10fb4e6ecc9acdf3813ae2bd748e443a5'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
def sha(b):return hashlib.sha256(b).hexdigest()
def main():
 start=time.monotonic();data=base64.b64decode((D/'payload.b64').read_bytes(),validate=True);assert sha(data)==EXPECTED
 with tarfile.open(fileobj=io.BytesIO(data),mode='r:gz') as archive:
  members=archive.getmembers();assert {m.name for m in members}=={'baseline.patch','candidate.patch','manifest.json','qualify_arm.py'} and len(members)==4
  for m in members:
   assert m.isfile() and m.size<500000
   with (D/m.name).open('xb') as f:f.write(archive.extractfile(m).read())
 manifest=json.loads((D/'manifest.json').read_text())
 for name in ['baseline','candidate']:assert sha((D/(name+'.patch')).read_bytes())==manifest[name+'_patch_sha256']
 before={name:sha((DONOR/name).read_bytes()) for name in manifest['donor_files']};assert before==manifest['donor_files']
 for name in ['baseline','source']:
  target=D/name;target.mkdir(exist_ok=False)
  for directory in ['source','include','tests']:shutil.copytree(DONOR/directory,target/directory)
  shutil.copy2(DONOR/'Makefile',target/'Makefile')
  subprocess.run(['git','apply',str(D/'baseline.patch')],cwd=target,check=True)
  for file,digest in manifest['baseline_files'].items():assert sha((target/file).read_bytes())==digest,file
 subprocess.run(['git','apply',str(D/'candidate.patch')],cwd=D/'source',check=True)
 for name,digest in manifest['files'].items():assert sha((D/'source'/name).read_bytes())==digest,name
 cpu={}
 for line in pathlib.Path('/proc/cpuinfo').read_text().split('\n\n')[0].splitlines():
  key,_,value=line.partition(':')
  if key.strip() in ['vendor_id','model name']:cpu[key.strip()]=value.strip()
 prepared={'archive_sha256':EXPECTED,'donor_before':before,'source_sha256':manifest['files'],'candidate_commit':manifest['candidate_commit'],'base_input_mode':manifest['base_input_mode'],'host_machine':platform.machine(),'host_cpu':cpu}
 (D/'prepared.json').write_text(json.dumps(prepared,indent=2)+'\n')
 cmd=[sys.executable,'-B',str(D/'qualify_arm.py'),str(D/'source'),str(D/'baseline'),str(D/'qualification-01')]
 with (D/'validation.stdout').open('xb') as out,(D/'validation.stderr').open('xb') as err:result=subprocess.run(cmd,stdout=out,stderr=err)
 after={name:sha((DONOR/name).read_bytes()) for name in manifest['donor_files']};assert before==after
 receipt={'schema':'mmx-compare-wsl-driver-v1','argv':cmd,'exit_code':result.returncode,'elapsed_seconds':time.monotonic()-start,'donor_before':before,'donor_after':after,'physical_execution':False}
 (D/'driver-result.json').write_text(json.dumps(receipt,indent=2)+'\n');print(json.dumps(receipt),flush=True)
 return result.returncode
with (D/'driver.stdout').open('x') as out,(D/'driver.stderr').open('x') as err,contextlib.redirect_stdout(out),contextlib.redirect_stderr(err):
 try:status=main()
 except BaseException as e:
  traceback.print_exc();(D/'driver-error.json').write_text(json.dumps({'error':repr(e),'physical_execution':False})+'\n');status=1
sys.exit(status)
