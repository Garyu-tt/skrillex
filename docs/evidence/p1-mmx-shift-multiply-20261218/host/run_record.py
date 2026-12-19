import sys,json,time,subprocess,hashlib,resource
from pathlib import Path
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
out=Path(__file__).resolve().parent
name=sys.argv[1];argv=sys.argv[2:]
start=time.monotonic()
with (out/(name+'.stdout')).open('wb') as stdout,(out/(name+'.stderr')).open('wb') as stderr:
    r=subprocess.run(argv,stdout=stdout,stderr=stderr,cwd='/workspace/scratch/2c4a84bc3181/skrillex-mmx-shift-multiply')
record={'name':name,'argv':argv,'returncode':r.returncode,'seconds':time.monotonic()-start}
for stream in ['stdout','stderr']:record[stream+'_sha256']=hashlib.sha256((out/(name+'.'+stream)).read_bytes()).hexdigest()
p=out/'commands-development.json';records=json.loads(p.read_text()) if p.exists() else [];records.append(record);p.write_text(json.dumps(records,indent=2)+'\n')
print(json.dumps(record),flush=True)
sys.exit(r.returncode)
