import hashlib,json,subprocess,sys,shutil,tarfile,io
from pathlib import Path
R=Path('/workspace/scratch/36b210e80f6e/skrillex/docs/evidence/p1-stock-honest-cpu-20261218')
D=Path(__file__).resolve().parent
sha=lambda b:hashlib.sha256(b).hexdigest()
record=lambda p:{'bytes':len(p.read_bytes()),'sha256':sha(p.read_bytes())}
def load(p):return json.loads(p.read_bytes())
def write(p,j):p.write_text(json.dumps(j,indent=2)+'\n')
def require(c,m):
 if not c:raise RuntimeError(m)
require(sha((R/'manifest.json').read_bytes())=='a5115c2b49d28123967cfe66e91f4888ffd53a25b26a20efb7d0bec346cab15d','snapshot changed')
top=load(R/'manifest.json');require(len(top['files'])==151,'seal count')
require({p.relative_to(R).as_posix() for p in R.rglob('*') if p.is_file()}==set(top['files'])|{'manifest.json'},'inventory')
for n,v in top['files'].items():require(record(R/n)==v,n)
S=R/'attempt-02';request=load(S/'run-01/operator-stop-request.json');sent=load(S/'run-01/operator-stop-sent.json');runner=load(S/'run-01/runner-identity.json');started=load(S/'run-01/started.json');obs=load(S/'final-observation-v2.json')
require((sent['pid'],sent['starttime'])==(request['supervisor_pid'],request['supervisor_starttime']),'stop target')
require(sent['signal']=='SIGTERM' and request['natural_runner_stop'] is False,'stop reason')
require(request['runner_identity']==runner,'runner identity')
expected={(sent['pid'],sent['starttime']),(runner['pid'],runner['starttime']),(started['timeout_pid'],started['timeout_starttime'])}
require({(p['pid'],p['starttime']) for p in obs['original_processes']}==expected,'stopped identity set')
for stream,key in [('serial','serial'),('runner','runner_prefix')]:
 prefix=(S/f'run-01/operator-stop-{stream}-prefix.log').read_bytes();final=(S/f'run-01/{stream}.log').read_bytes()
 require(final.startswith(prefix),'preserved '+stream+' prefix')
 require(len(prefix)==request[key+'_bytes'] and sha(prefix)==request[key+'_sha256'],'prefix record')
with tarfile.open(R/'transport/attempt-02-initial-derived.tgz') as t:
 members=t.getmembers();require(all(m.isfile() and '..' not in Path(m.name).parts and not Path(m.name).is_absolute() for m in members),'initial archive member')
 raw={m.name:t.extractfile(m).read() for m in members};manifest=json.loads(raw['export-manifest.json']);require(set(raw)==set(manifest['files'])|{'export-manifest.json'},'initial inventory')
 for n,v in manifest['files'].items():require({'bytes':len(raw[n]),'sha256':sha(raw[n])}==v,'initial '+n)
 require(raw['final-observation.json']==(S/'final-observation.json').read_bytes(),'initial summary exact')
 require(json.loads(raw['final-observation.json'])['guest_frame_count']==1,'old error preserved')
 for n in ['run-01/serial.log','run-01/runner.log','capture/events.jsonl']:
  require(raw[n]==(S/n).read_bytes(),'raw bytes changed '+n)
records=[]
def run(label,path):
 for mode in ['', '-O']:
  name=label+('-optimized' if mode else '')
  argv=[sys.executable]+([mode] if mode else [])+[str(path/'verify.py'),str(path)]
  p=subprocess.run(argv,capture_output=True,timeout=30)
  for k,b in [('stdout',p.stdout),('stderr',p.stderr)]:(D/(name+'.'+k)).write_bytes(b)
  records.append({'name':name,'argv':argv,'returncode':p.returncode,'stdout_sha256':sha(p.stdout),'stderr_sha256':sha(p.stderr),'tail':p.stderr.decode()[-240:]})
run('positive',R)
def reseal(P):
 S=P/'attempt-02';obs=load(S/'final-observation-v2.json');obs['correction']['superseded_sha256']=sha((S/'final-observation.json').read_bytes());write(S/'final-observation-v2.json',obs)
 for sub,m in [('attempt-01','export-manifest.json'),('attempt-02','export-manifest.json'),('attempt-02','export-manifest-v2.json')]:
  d=P/sub;j=load(d/m)
  if m=='export-manifest-v2.json':j['boundary']=obs
  j['files']={n:record(d/n) for n in j['files']};write(d/m,j)
 for tarname,sub,m in [('attempt-01-original.tgz','attempt-01','export-manifest.json'),('attempt-02-initial-derived.tgz','attempt-02','export-manifest.json'),('attempt-02-corrected.tgz','attempt-02','export-manifest-v2.json')]:
  with tarfile.open(P/'transport'/tarname,'w:gz') as t:
   for n in sorted(set(load(P/sub/m)['files'])|{m}):t.add(P/sub/n,arcname=n,recursive=False)
 j=load(P/'manifest.json');j['files']={n:record(P/n) for n in j['files']};write(P/'manifest.json',j)
for kind in ['frame-count','natural-stop','final-count','wrong-stop-pid']:
 P=D/('copy-'+kind);shutil.copytree(R,P)
 path=P/'attempt-02/final-observation-v2.json';j=load(path)
 if kind=='frame-count':j['guest_frame_count']=1
 if kind=='natural-stop':j.update(raw_exit_code=0,supervisor_stop_reason='natural-runner-stop')
 if kind=='final-count':j.update(exact_final_retired_available=True,exact_final_retired=172225876)
 write(path,j)
 if kind=='natural-stop':
  p=P/'attempt-02/run-01/result.json';j=load(p);j.update(exit_code=0,stop_reason='natural-runner-stop');write(p,j)
 if kind=='wrong-stop-pid':
  p=P/'attempt-02/run-01/operator-stop-sent.json';j=load(p);j['pid']=1;write(p,j)
 reseal(P);run(kind,P)
require(all(x['returncode']==0 for x in records[:2]),'positive failed')
require(all(x['returncode']!=0 for x in records[2:8]),'semantic negative missed')
require(sha((R/'manifest.json').read_bytes())=='a5115c2b49d28123967cfe66e91f4888ffd53a25b26a20efb7d0bec346cab15d','original changed')
write(D/'result.json',{'snapshot_manifest_sha256':sha((R/'manifest.json').read_bytes()),'raw_fact_review':'PASS','sealed_artifacts':151,'initial_archive_crosscheck':'PASS','raw_stop_identity_and_prefix_check':'PASS','records':records})
print(json.dumps({'raw_fact_review':'PASS','records':[{k:v for k,v in x.items() if k in ['name','returncode','tail']} for x in records]},indent=2))
