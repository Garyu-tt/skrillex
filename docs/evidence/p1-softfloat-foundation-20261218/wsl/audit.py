import pathlib,subprocess,json,hashlib
r=pathlib.Path('/tmp/p1-softfloat-proshka-20261218-v1');w=pathlib.Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-softfloat-proshka-20261218-v1')
objects=sorted((r/'build-qualified/aarch64/softfloat').rglob('*.o'));o=r/'build-qualified/aarch64/combined.o';subprocess.run(['aarch64-linux-gnu-gcc','-nostdlib','-r',*map(str,objects),'-o',str(o)],check=True)
commands=[['aarch64-linux-gnu-nm','-u',str(o)],['aarch64-linux-gnu-size',str(o)],['aarch64-linux-gnu-readelf','-SW',str(o)],['aarch64-linux-gnu-g++','--version'],['qemu-aarch64','--version'],['lscpu']]
for i,c in enumerate(commands):
 p=subprocess.run(c,check=True,capture_output=True);(w/('audit-'+str(i)+'.stdout')).write_bytes(p.stdout);(w/('audit-'+str(i)+'.stderr')).write_bytes(p.stderr)
 if i==0:assert not p.stdout.strip()
 if i==2:assert all(s not in p.stdout for s in [b'.init_array',b'.tdata',b'.tbss'])
print(json.dumps({'objects':len(objects),'sha256':hashlib.sha256(o.read_bytes()).hexdigest(),'undefined_symbols':0,'tls_or_constructors':False}))
