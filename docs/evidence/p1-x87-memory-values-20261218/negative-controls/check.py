import json,hashlib,shutil,subprocess,sys
from pathlib import Path
D=Path(__file__).resolve().parent
E=Path(sys.argv[1]) if len(sys.argv)>1 else Path('/workspace/scratch/2c4a84bc3181/skrillex-x87-memory/docs/evidence/p1-x87-memory-values-20261218')
sha=lambda b:hashlib.sha256(b).hexdigest()
def load(p):return json.loads(p.read_bytes())
def save(p,j):p.write_text(json.dumps(j,indent=2)+'\n')
def require(c,m):
 if not c:raise RuntimeError(m)
def reseal(P):
 m=load(P/'manifest.json')
 for n in m['artifacts']:
  b=(P/n).read_bytes();m['artifacts'][n]={'bytes':len(b),'sha256':sha(b)}
 save(P/'manifest.json',m)
original=sha((E/'manifest.json').read_bytes());records=[]
for kind,reason in [('artifact-bitflip','Artifact seal mismatch'),('extra-file','Artifact inventory differs'),('resealed-corpus','Value corpus/count/mode mismatch'),('resealed-donor','ARM driver status or donor changed'),('resealed-intel-profile','Native profile result'),('resealed-fpu-claim','Summary does not match verified evidence')]:
 P=D/('copy-'+kind);shutil.copytree(E,P)
 if kind=='artifact-bitflip':
  p=P/'host/o2-x64-x87-memory.stdout';b=p.read_bytes();p.write_bytes(bytes([b[0]^1])+b[1:])
 elif kind=='extra-file':(P/'unexpected.txt').write_text('unexpected artifact\n')
 elif kind=='resealed-corpus':
  p=P/'arm/qualification-01/run-x64-x87-memory.stdout';p.write_text(p.read_text().replace('ba72b97764968f6663214140ef0328241e9bca256c73fc8d3f80c62dc1785d56','0'*64))
  c=P/'arm/qualification-01/commands.json';j=load(c)
  for r in j:
   if r['name']=='run-x64-x87-memory':r['stdout_sha256']=sha(p.read_bytes())
  save(c,j);reseal(P)
 elif kind=='resealed-donor':
  p=P/'arm/driver-result.json';j=load(p);j['donor_after']['tree']='0'*40;save(p,j);reseal(P)
 elif kind=='resealed-intel-profile':
  p=P/'native-intel/1.stdout';p.write_text(p.read_text().replace('partial_stores=12','partial_stores=11'))
  q=P/'native-intel/result.json';j=load(q);j[1]['stdout']=p.read_text();save(q,j);reseal(P)
 else:
  p=P/'summary.json';j=load(p);j['cpuid_fpu_promoted']=True;save(p,j);reseal(P)
 for option in [[],['-O']]:
  name=kind+('-optimized' if option else '');argv=[sys.executable]+option+[str(P/'verify.py'),'--evidence-dir',str(P)]
  r=subprocess.run(argv,capture_output=True,timeout=30)
  for k,b in [('stdout',r.stdout),('stderr',r.stderr)]:(D/(name+'.'+k)).write_bytes(b)
  require(r.returncode!=0 and reason in r.stderr.decode(),name+' did not fail for '+reason)
  records.append({'name':name,'argv':argv,'returncode':r.returncode,'expected_reason':reason,'stdout_sha256':sha(r.stdout),'stderr_sha256':sha(r.stderr)})
require(sha((E/'manifest.json').read_bytes())==original,'original snapshot changed')
save(D/'result.json',{'status':'PASS','original_manifest_sha256':original,'negative_cases':6,'normal_and_optimized_executions':12,'records':records})
print('PASS 6 negative copies / 12 normal-and-optimized rejections')
