#!/usr/bin/env python3
import pathlib,subprocess,json,hashlib,base64,tarfile,io,sys,time,traceback,contextlib,resource
D=pathlib.Path(__file__).resolve().parent
DONOR=D.parent/'p1-integrated-runtime-proshka-20261218-v3/source'
EXPECTED='52daf1581cec71d599c5065adacbee9a471aec60d448c78370b90f83e06ab4d9'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
if sys.flags.optimize:raise RuntimeError('Qualification driver requires enabled assertions')
def sha(b):return hashlib.sha256(b).hexdigest()
def git(where,*args):return subprocess.check_output(['git','-C',str(where),*args],text=True).strip()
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
 patch=(D/'review-harness.patch').read_bytes();assert sha(patch)=='4fd50d47c9ccb2218ca34c613d168b2a6ea4372b62e7d40abf3ae289abbeba55'
 subprocess.run(['git','-C',str(D/'source'),'apply','--index',str(D/'review-harness.patch')],check=True)
 assert sha((D/'source/tests/x64_sse_softfloat_regression.c').read_bytes())=='9ba8db21087d4a955e60cfa02858788fd06c0725f3121ac44637d51c8a4c4cd8'
 manifest['files']['tests/x64_sse_softfloat_regression.c']='9ba8db21087d4a955e60cfa02858788fd06c0725f3121ac44637d51c8a4c4cd8'
 (D/'prepared.json').write_text(json.dumps({'archive_sha256':EXPECTED,'qualification_commit':'1de175cc1b78287f854e2f3017a6607983290463','review_harness_patch_sha256':'4fd50d47c9ccb2218ca34c613d168b2a6ea4372b62e7d40abf3ae289abbeba55','donor_before':donor_before,'source_sha256':manifest['files'],'staged_diff_sha256':sha(subprocess.check_output(['git','-C',str(D/'source'),'diff','--cached','--binary']))},indent=2)+'\n')
 cmd=[sys.executable,'-B',str(D/'qualify_arm.py'),str(D/'source'),str(D/'baseline'),str(D/'qualification-01')]
 with (D/'validation.stdout').open('xb') as out,(D/'validation.stderr').open('xb') as err:result=subprocess.run(cmd,stdout=out,stderr=err)
 donor_after={'head':git(DONOR,'rev-parse','HEAD'),'tree':git(DONOR,'rev-parse','HEAD^{tree}'),'status':git(DONOR,'status','--porcelain')}
 assert donor_before==donor_after
 receipt={'schema':'sse-softfloat-wsl-driver-v1','argv':cmd,'exit_code':result.returncode,'elapsed_seconds':time.monotonic()-start,'donor_before':donor_before,'donor_after':donor_after,'physical_execution':False}
 (D/'driver-result.json').write_text(json.dumps(receipt,indent=2)+'\n');print(json.dumps(receipt),flush=True)
 return result.returncode
with (D/'driver.stdout').open('x') as out,(D/'driver.stderr').open('x') as err,contextlib.redirect_stdout(out),contextlib.redirect_stderr(err):
 try:status=main()
 except BaseException as e:
  traceback.print_exc();(D/'driver-error.json').write_text(json.dumps({'error':repr(e),'physical_execution':False})+'\n');status=1
sys.exit(status)
