import hashlib,json,pathlib,shutil,subprocess,sys,tempfile
ROOT=pathlib.Path('/workspace/scratch/36b210e80f6e/skrillex/docs/evidence/p1-stock-honest-cpu-20261218')
OUT=pathlib.Path('/workspace/scratch/2c4a84bc3181/honest-packet-negative-controls-01');OUT.mkdir()
def put(p,d):p.write_text(json.dumps(d,indent=2)+'\n')
def change(root,name,func):
 p=root/name;d=json.loads(p.read_bytes());func(d);put(p,d)
def seal(root):
 for name in ['attempt-01/export-manifest.json','attempt-02/export-manifest.json','attempt-02/export-manifest-v2.json','manifest.json']:
  p=root/name;d=json.loads(p.read_bytes())
  for rel in d['files']:
   b=(p.parent/rel).read_bytes();d['files'][rel]={'bytes':len(b),'sha256':hashlib.sha256(b).hexdigest()}
  put(p,d)
def summary(root,key,value):
 change(root,'attempt-02/final-observation-v2.json',lambda d:d.update({key:value}))
 change(root,'attempt-02/export-manifest-v2.json',lambda d:d['boundary'].update({key:value}))
cases=[
 ('frame-count-from-artifact',lambda p:summary(p,'guest_frame_count',1),'artifact falsely counted as guest frame'),
 ('natural-stop-overclaim',lambda p:change(p,'attempt-02/run-01/result.json',lambda d:d.update(exit_code=0,stop_reason='natural')),'external stop misclassified'),
 ('exact-final-overclaim',lambda p:summary(p,'exact_final_retired_available',True),'invented exact final count'),
 ('source-disk-hash-changed',lambda p:change(p,'attempt-02/run-01/result.json',lambda d:d.update(source_disk_final_sha256='0'*64)),'source disk changed'),
 ('same-writable-inode',lambda p:change(p,'attempt-02/run-01/result.json',lambda d:d['mutable_disk_before'].update(st_ino=json.loads((p/'attempt-01/run-01/result.json').read_bytes())['mutable_disk_before']['st_ino'])),'retry reused first disk'),
 ('physical-overclaim',lambda p:change(p,'attempt-02/run-01/result.json',lambda d:d.update(physical_execution=True)),'acceptance overclaim'),
 ('extra-frame-file',lambda p:(p/'attempt-02/capture/forged-frame.rgba').write_bytes(b'fake'),'unexpected capture artifact'),
 ('altered-old-summary',lambda p:change(p,'attempt-02/final-observation.json',lambda d:d.update(guest_frame_count=0)),'correction provenance'),
]
records=[]
with tempfile.TemporaryDirectory(prefix='honest-packet-negative-') as tmp:
 for name,mutation,message in cases:
  target=pathlib.Path(tmp)/name;shutil.copytree(ROOT,target);mutation(target);seal(target)
  for optimized in [False,True]:
   argv=[sys.executable]+(['-O'] if optimized else [])+[str(target/'verify.py'),str(target)]
   r=subprocess.run(argv,capture_output=True,text=True)
   if r.returncode==0 or message not in r.stderr: raise RuntimeError((name,optimized,r.returncode,r.stdout,r.stderr))
   stem=name+('-optimized' if optimized else '')
   (OUT/(stem+'.stdout')).write_text(r.stdout);(OUT/(stem+'.stderr')).write_text(r.stderr)
   records.append({'case':name,'optimized':optimized,'returncode':r.returncode,'expected_failure':message})
put(OUT/'result.json',{'status':'PASS','resealed_mutations':len(cases),'executions':len(records),'cases':records,'physical_execution':False})
print(json.dumps({'status':'PASS','resealed_mutations':len(cases),'executions':len(records)}))
