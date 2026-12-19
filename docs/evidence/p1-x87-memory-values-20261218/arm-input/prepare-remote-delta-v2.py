from pathlib import Path
import io,tarfile,gzip,base64,hashlib,json
P=Path(r'C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0')
O=P/'p1-x87-memory-proshka-20261218-v1';D=P/'p1-x87-memory-proshka-20261218-v2'
sha=lambda b:hashlib.sha256(b).hexdigest()
old=base64.b64decode((O/'payload.b64').read_bytes(),validate=True)
assert sha(old)=='f72169decc6e1acb5d45fa86057a09cce860ddb12cc45246edac65304aa7aec5'
with tarfile.open(fileobj=io.BytesIO(old)) as t:
 members=t.getmembers();assert len(members)==4 and all(m.isfile() and m.size<500000 for m in members)
 content={m.name:t.extractfile(m).read() for m in members}
assert set(content)=={'baseline.patch','candidate.patch','manifest.json','qualify_arm.py'}
frag=gzip.decompress(base64.b64decode(''.join((D/('fragment-'+str(i)+'.b64')).read_text() for i in range(4)),validate=True))
assert sha(frag)=='d00842b693645d3eb782ef5b8f18e91983c965a0d8afae9f8b6accb88cae38c8'
patch=content['candidate.patch'];marker=b'diff --git a/tests/x64_x87_memory_native_oracle.c b/tests/x64_x87_memory_native_oracle.c\n'
s=patch.index(marker);e=patch.find(b'diff --git ',s+len(marker));e=len(patch) if e<0 else e
content['candidate.patch']=patch[:s]+frag+patch[e:]
assert sha(content['candidate.patch'])=='23510fd026acf171253c3a66b8e1ce5bc50844951897f36b94a0e1bad3da2b6c'
m=json.loads(content['manifest.json']);m.update(candidate_commit='03716e7b7da7cd1f09d86ee72dd53b25459febaf',candidate_tree='7a701d91b96a30741f41e0be73abd98c33fd4482',candidate_patch_sha256='23510fd026acf171253c3a66b8e1ce5bc50844951897f36b94a0e1bad3da2b6c',native_fault_cases=188)
m['files']['tests/x64_x87_memory_native_oracle.c']='ff706fe9741016139f6948645c498c36d68c5d899da181efcde2dc72ceb160a6'
content['manifest.json']=(json.dumps(m,indent=2)+'\n').encode();assert sha(content['manifest.json'])=='a8a15dad93bac72426713d891e6ab6ed21ea44e3c19e1baec6632217bce74b76'
b=io.BytesIO()
with tarfile.open(fileobj=b,mode='w') as t:
 for n in ['baseline.patch','candidate.patch','manifest.json','qualify_arm.py']:
  data=content[n];i=tarfile.TarInfo(n);i.size=len(data);i.mode=0o644;i.mtime=0;t.addfile(i,io.BytesIO(data))
g=io.BytesIO()
with gzip.GzipFile(fileobj=g,mode='wb',filename='',mtime=0) as f:f.write(b.getvalue())
archive=g.getvalue();assert sha(archive)=='ecec48dd0c85199a24fd2ff30bdc94f625c4632083d0fbb2def89801ca749a15'
with (D/'payload.b64').open('xb') as f:f.write(base64.b64encode(archive))
driver=(O/'driver.py').read_bytes();assert sha(driver)=='1b1e21510f3893b986bcd06539011470a67d41c7c617f4aec280b16da9708931'
driver=driver.replace(b'f72169decc6e1acb5d45fa86057a09cce860ddb12cc45246edac65304aa7aec5',b'ecec48dd0c85199a24fd2ff30bdc94f625c4632083d0fbb2def89801ca749a15');assert sha(driver)=='23915377d0b14cba3505514248ad8a00073d10091758613ce445cfe09a08db64'
with (D/'driver.py').open('xb') as f:f.write(driver)
r={'archive_sha256':sha(archive),'archive_bytes':len(archive),'driver_sha256':sha(driver),'driver_bytes':len(driver),'previous_packet_unchanged':sha(old)=='f72169decc6e1acb5d45fa86057a09cce860ddb12cc45246edac65304aa7aec5'}
with (D/'delta-prepared.json').open('x') as f:json.dump(r,f,indent=2)
print(json.dumps(r))
