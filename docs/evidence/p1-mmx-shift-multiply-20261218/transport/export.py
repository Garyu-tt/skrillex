import pathlib,json,hashlib,tarfile,io,gzip,base64
D=pathlib.Path(__file__).resolve().parent
assert json.loads((D/'driver-result.json').read_bytes())['exit_code']==0
Q=D/'qualification-01'
assert json.loads((Q/'result.json').read_bytes())['pass']
items={str(f.relative_to(D)):f.read_bytes() for f in Q.iterdir() if f.is_file() and f.suffix in ('.json','.stdout','.stderr')}
for n in ['driver.py','driver-result.json','driver.stdout','driver.stderr','validation.stdout','validation.stderr','manifest.json','qualify_arm.py','prepared.json','launch.json','launch-intent.json']:items[n]=(D/n).read_bytes()
b=io.BytesIO()
with tarfile.open(fileobj=b,mode='w') as t:
 for n,d in sorted(items.items()):
  x=tarfile.TarInfo(n);x.size=len(d);x.mode=420;x.mtime=0;t.addfile(x,io.BytesIO(d))
z=gzip.compress(b.getvalue(),mtime=0)
print(json.dumps({'bytes':len(z),'sha256':hashlib.sha256(z).hexdigest(),'files':{n:{'size':len(d),'sha256':hashlib.sha256(d).hexdigest()} for n,d in sorted(items.items())},'data_b64':base64.b64encode(z).decode()}))
