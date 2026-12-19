import pathlib,json,hashlib,tarfile,base64
D=pathlib.Path(__file__).resolve().parent
def sha(data): return hashlib.sha256(data).hexdigest()
def need(ok,message):
 if not ok: raise RuntimeError(message)
def record(p):
 b=p.read_bytes();return {'bytes':len(b),'sha256':sha(b)}
with tarfile.open(D/'final-evidence-01.tgz','r:gz') as archive:
 raw_manifest=archive.extractfile('export-manifest.json').read()
with (D/'export-manifest.json').open('xb') as f:f.write(raw_manifest)
old=json.loads(raw_manifest)
for name,item in old['files'].items():
 p=D/name;need(p.is_file() and not p.is_symlink() and record(p)==item,'old seal '+name)
events=[json.loads(line) for line in (D/'capture/events.jsonl').read_text().splitlines() if line.strip()]
capture=sorted(str(p.relative_to(D)) for p in (D/'capture').rglob('*') if p.is_file())
need(capture==['capture/events.jsonl'],'unexpected capture files')
need(len(events)==1 and events[0]['event']=='open' and events[0]['physical_output'] is False,'unexpected capture events')
original=(D/'final-observation.json').read_bytes()
need(sha(original)=='0c106d16a30defb3ebf58d1256bd95e9bdac6b30728ad02280ec7d5342b3f131','summary changed')
corrected=json.loads(original)
need(corrected['guest_frame_count']==1,'unexpected old derived count')
corrected.update({
 'schema':'honest-hosted-final-observation-v2',
 'guest_frame_count':0,
 'capture_artifact_count':len(capture),
 'capture_open_events':1,
 'frame_event_count':0,
 'guest_frames_observed':False,
 'correction':{
  'supersedes':'final-observation.json',
  'superseded_sha256':sha(original),
  'supersedes_export_boundary':'export-manifest.json',
  'reason':'The initial derived summary counted capture artifacts as frames. The sole capture artifact contains one renderer-open event and no guest frame. Original raw files and the initial derived summary are preserved.'
 }})
with (D/'final-observation-v2.json').open('x') as out:out.write(json.dumps(corrected,indent=2)+'\n')
files=dict(old['files'])
for name in ['export-manifest.json','final-observation-v2.json','correct_export_v2.py','correct_export_v3.py']:files[name]=record(D/name)
manifest={'schema':'honest-hosted-final-evidence-v2','authoritative_observation':'final-observation-v2.json','boundary':corrected,'files':files}
with (D/'export-manifest-v2.json').open('x') as out:out.write(json.dumps(manifest,indent=2)+'\n')
names=sorted(files)+['export-manifest-v2.json']
target=D/'final-evidence-02.tgz'
with target.open('xb') as f:
 with tarfile.open(fileobj=f,mode='w:gz') as archive:
  for name in names:archive.add(D/name,arcname=name,recursive=False)
data=target.read_bytes()
print(json.dumps({'archive':str(target),'bytes':len(data),'sha256':sha(data),'sealed_files':len(files),'boundary':corrected,'base64':base64.b64encode(data).decode()}))
