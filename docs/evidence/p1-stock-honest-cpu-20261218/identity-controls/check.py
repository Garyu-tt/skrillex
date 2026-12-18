import hashlib,io,json,pathlib,shutil,subprocess,sys,tarfile,tempfile
ROOT=pathlib.Path('/workspace/scratch/36b210e80f6e/skrillex/docs/evidence/p1-stock-honest-cpu-20261218')
OUT=pathlib.Path('/workspace/scratch/2c4a84bc3181/honest-identity-controls-01');OUT.mkdir()
def put(p,d):p.write_text(json.dumps(d,indent=2)+'\n')
def rec(p):
 b=p.read_bytes();return {'bytes':len(b),'sha256':hashlib.sha256(b).hexdigest()}
def load(p):return json.loads(p.read_bytes())
def change(root,name,func):
 p=root/name;d=load(p);func(d);put(p,d)
def top(root):
 p=root/'manifest.json';d=load(p);d['files']={n:rec(root/n) for n in d['files']};put(p,d)
def seal(root):
 for name in ['attempt-01/export-manifest.json','attempt-02/export-manifest.json','attempt-02/export-manifest-v2.json']:
  p=root/name;d=load(p)
  if name.endswith('-v2.json'):d['boundary']=load(root/'attempt-02/final-observation-v2.json')
  d['files']={n:rec(p.parent/n) for n in d['files']};put(p,d)
 for name,sub,manifest in [('attempt-01-original.tgz','attempt-01','export-manifest.json'),('attempt-02-initial-derived.tgz','attempt-02','export-manifest.json'),('attempt-02-corrected.tgz','attempt-02','export-manifest-v2.json')]:
  p=root/sub
  with tarfile.open(root/'transport'/name,'w:gz') as archive:
   for n in sorted(set(load(p/manifest)['files'])|{manifest}):archive.add(p/n,arcname=n,recursive=False)
 top(root)
def prefix(root):
 p=root/'attempt-02/run-01/operator-stop-serial-prefix.log';b=p.read_bytes();p.write_bytes(bytes([b[0]^1])+b[1:])
cases=[
 ('wrong-stop-pid',lambda p:change(p,'attempt-02/run-01/operator-stop-sent.json',lambda d:d.update(pid=1)),'stop target identity mismatch'),
 ('wrong-runner-starttime',lambda p:change(p,'attempt-02/run-01/operator-stop-request.json',lambda d:d['runner_identity'].update(starttime='1')),'stop runner identity mismatch'),
 ('wrong-absent-process',lambda p:change(p,'attempt-02/final-observation-v2.json',lambda d:d['original_processes'][0].update(pid=1)),'stopped process identity set'),
 ('changed-preserved-prefix',prefix,'preserved stop prefix mismatch'),
 ('wrong-prefix-receipt',lambda p:change(p,'attempt-02/run-01/operator-stop-request.json',lambda d:d.update(runner_prefix_sha256='0'*64)),'stop prefix receipt mismatch'),
 ('changed-initial-archive',lambda p:None,'archive content'),
]
records=[]
with tempfile.TemporaryDirectory(prefix='honest-identity-negative-') as tmp:
 for name,mutation,expected in cases:
  p=pathlib.Path(tmp)/name;shutil.copytree(ROOT,p);mutation(p);seal(p)
  if name=='changed-initial-archive':
   tpath=p/'transport/attempt-02-initial-derived.tgz'
   with tarfile.open(tpath) as archive:raw={m.name:archive.extractfile(m).read() for m in archive.getmembers()}
   member='run-01/serial.log';raw[member]=b'X'+raw[member][1:]
   m=json.loads(raw['export-manifest.json']);m['files'][member]={'bytes':len(raw[member]),'sha256':hashlib.sha256(raw[member]).hexdigest()};raw['export-manifest.json']=(json.dumps(m,indent=2)+'\n').encode()
   with tarfile.open(tpath,'w:gz') as archive:
    for n,b in sorted(raw.items()):
     info=tarfile.TarInfo(n);info.size=len(b);archive.addfile(info,io.BytesIO(b))
   top(p)
  for optimized in [False,True]:
   argv=[sys.executable]+(['-O'] if optimized else [])+[str(p/'verify.py'),str(p)]
   r=subprocess.run(argv,capture_output=True,text=True)
   if r.returncode==0 or expected not in r.stderr:raise RuntimeError((name,optimized,r.returncode,r.stdout,r.stderr))
   stem=name+('-optimized' if optimized else '')
   (OUT/(stem+'.stdout')).write_text(r.stdout);(OUT/(stem+'.stderr')).write_text(r.stderr)
   records.append({'case':name,'optimized':optimized,'returncode':r.returncode,'expected_failure':expected})
put(OUT/'result.json',{'status':'PASS','fully_resealed_mutations':6,'executions':12,'cases':records,'physical_execution':False})
print(json.dumps({'status':'PASS','fully_resealed_mutations':6,'executions':12}))
