import pathlib,tarfile,hashlib,subprocess,json,time
w=pathlib.Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-softfloat-proshka-20261218-v1');r=pathlib.Path('/tmp/p1-softfloat-proshka-20261218-v1');r.mkdir(exist_ok=False)
b=(w/'source.tgz').read_bytes();assert hashlib.sha256(b).hexdigest()=='7e5a05a2db22d3561e2be7235cf4848e0de8934fd0fb97e6366c15e1064ec576'
with tarfile.open(w/'source.tgz')as t:
 for m in t.getmembers():
  assert m.isfile() and not m.name.startswith('/') and '..'not in pathlib.PurePosixPath(m.name).parts
  p=r/m.name;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(t.extractfile(m).read())
records=[]
commands=[['make','-j4','BUILD_DIR=build-qualified','check-x86-softfloat-oracle'],['make','-j4','BUILD_DIR=build-qualified','check-x86-softfloat-aarch64']]
for i,c in enumerate(commands):
 start=time.time();a=w/(str(i)+'.stdout');b=w/(str(i)+'.stderr')
 with a.open('wb')as out,b.open('wb')as err:q=subprocess.run(c,cwd=r,stdout=out,stderr=err,timeout=120)
 record={'argv':c,'exit':q.returncode,'seconds':time.time()-start,'stdout_sha256':hashlib.sha256(a.read_bytes()).hexdigest(),'stderr_sha256':hashlib.sha256(b.read_bytes()).hexdigest()};records.append(record);(w/'commands.json').write_text(json.dumps(records,indent=2));print(json.dumps(record),flush=True)
 if q.returncode:raise SystemExit(q.returncode)
print('QUALIFICATION PASS',flush=True)
