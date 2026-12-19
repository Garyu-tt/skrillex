#!/usr/bin/env python3
import pathlib,subprocess,json,hashlib,base64,tarfile,io,sys,time,traceback,contextlib,resource,platform,os
D=pathlib.Path(__file__).resolve().parent
DONOR=D.parent/'p1-integrated-runtime-proshka-20261218-v3/source'
EXPECTED='0f55bb428c11fc34ec086c9d32e96b3e7ca7e809f610a518aac55367f76714f3'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
def sha(b):return hashlib.sha256(b).hexdigest()
def git(where,*args):return subprocess.check_output(['git','-C',str(where),*args],text=True,env={**os.environ,'GIT_OPTIONAL_LOCKS':'0'}).strip()
def main():
 start=time.monotonic();data=base64.b64decode((D/'payload.b64').read_bytes(),validate=True);assert sha(data)==EXPECTED
 with tarfile.open(fileobj=io.BytesIO(data),mode='r:gz') as archive:
  members=archive.getmembers();assert {m.name for m in members}=={'baseline.patch','candidate.patch','manifest.json','qualify_arm.py'} and len(members)==4
  for m in members:
   assert m.isfile() and m.size<500000
   with (D/m.name).open('xb') as f:f.write(archive.extractfile(m).read())
 manifest=json.loads((D/'manifest.json').read_text())
 for name in ['baseline','candidate']:assert sha((D/(name+'.patch')).read_bytes())==manifest[name+'_patch_sha256']
 donor_before={'head':git(DONOR,'rev-parse','HEAD'),'tree':git(DONOR,'rev-parse','HEAD^{tree}'),'status':git(DONOR,'status','--porcelain')}
 assert donor_before=={'head':manifest['donor_commit'],'tree':manifest['donor_tree'],'status':''}
 for name in ['baseline','source']:
  target=D/name;assert not target.exists()
  subprocess.run(['git','clone','--no-hardlinks','--no-checkout',str(DONOR),str(target)],check=True)
  subprocess.run(['git','-C',str(target),'checkout','--detach',manifest['donor_commit']],check=True)
  assert git(target,'rev-parse','HEAD^{tree}')==manifest['donor_tree'] and not git(target,'status','--porcelain')
  subprocess.run(['git','-C',str(target),'apply','--index',str(D/'baseline.patch')],check=True)
  for file,digest in manifest['baseline_files'].items():assert sha((target/file).read_bytes())==digest,file
 subprocess.run(['git','-C',str(D/'source'),'apply','--index',str(D/'candidate.patch')],check=True)
 for name,digest in manifest['files'].items():assert sha((D/'source'/name).read_bytes())==digest,name
 (D/'prepared.json').write_text(json.dumps({'archive_sha256':EXPECTED,'donor_before':donor_before,'source_sha256':manifest['files'],'candidate_commit':manifest['candidate_commit'],'host_machine':platform.machine(),'host_cpu':{k.strip():v.strip() for line in pathlib.Path('/proc/cpuinfo').read_text().split('\n\n')[0].splitlines() for k,_,v in [line.partition(':')] if k.strip() in ['vendor_id','model name']},'staged_diff_sha256':sha(subprocess.check_output(['git','-C',str(D/'source'),'diff','--cached','--binary']))},indent=2)+'\n')
 cmd=[sys.executable,'-B',str(D/'qualify_arm.py'),str(D/'source'),str(D/'baseline'),str(D/'qualification-01')]
 with (D/'validation.stdout').open('xb') as out,(D/'validation.stderr').open('xb') as err:result=subprocess.run(cmd,stdout=out,stderr=err,timeout=1200)
 for file,digest in manifest['files'].items():assert sha((D/'source'/file).read_bytes())==digest,file
 donor_after={'head':git(DONOR,'rev-parse','HEAD'),'tree':git(DONOR,'rev-parse','HEAD^{tree}'),'status':git(DONOR,'status','--porcelain')}
 assert donor_before==donor_after
 receipt={'schema':'mmx-shift-multiply-wsl-driver-v1','argv':cmd,'exit_code':result.returncode,'elapsed_seconds':time.monotonic()-start,'donor_before':donor_before,'donor_after':donor_after,'physical_execution':False}
 (D/'driver-result.json').write_text(json.dumps(receipt,indent=2)+'\n');print(json.dumps(receipt),flush=True)
 return result.returncode
with (D/'driver.stdout').open('x') as out,(D/'driver.stderr').open('x') as err,contextlib.redirect_stdout(out),contextlib.redirect_stderr(err):
 try:status=main()
 except BaseException as e:
  traceback.print_exc();(D/'driver-error.json').write_text(json.dumps({'error':repr(e),'physical_execution':False})+'\n');status=1
sys.exit(status)
