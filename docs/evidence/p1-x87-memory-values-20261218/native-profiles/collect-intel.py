from pathlib import Path
import subprocess,hashlib,json,tarfile,io
D=Path(r'C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0\p1-x87-memory-proshka-20261218-v1\native-profiles-05')
W='/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-x87-memory-proshka-20261218-v1/native-profiles-05'
r=[]
for i,c in enumerate([['uname','-a'],['getconf','PAGESIZE'],['cc','--version'],['objdump','-drwC',W+'/probe']]):
 p=subprocess.run(['wsl.exe','-d','Ubuntu','--']+c,capture_output=True,timeout=30)
 for k,b in [('stdout',p.stdout),('stderr',p.stderr)]:
  with (D/('metadata-'+str(i)+'.'+k)).open('xb') as f:f.write(b)
 r.append({'argv':c,'code':p.returncode});assert p.returncode==0
with (D/'metadata.json').open('x') as f:json.dump(r,f,indent=2)
b=io.BytesIO()
with tarfile.open(fileobj=b,mode='w:gz') as t:
 for p in sorted(D.iterdir()):
  if p.is_file() and p.suffix in ['.c','.json','.stdout','.stderr']:t.add(p,arcname=p.name,recursive=False)
data=b.getvalue()
with (D/'native-evidence.tgz').open('xb') as f:f.write(data)
print(json.dumps({'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}))
