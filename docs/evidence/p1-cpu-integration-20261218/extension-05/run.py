from pathlib import Path
import subprocess, json, time, hashlib
repo=Path('/workspace/scratch/36b210e80f6e/skrillex')
out=Path(__file__).resolve().parent
build=out/'build'
records=[]
def run(name,argv):
 t=time.monotonic()
 with (out/(name+'.stdout')).open('wb') as stdout,(out/(name+'.stderr')).open('wb') as stderr:
  r=subprocess.run(argv,cwd=repo,stdout=stdout,stderr=stderr)
 record=dict(name=name,argv=argv,returncode=r.returncode,seconds=time.monotonic()-t)
 for stream in ('stdout','stderr'): record[stream+'_sha256']=hashlib.sha256((out/(name+'.'+stream)).read_bytes()).hexdigest()
 records.append(record);(out/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
 print(name,r.returncode,flush=True)
 if r.returncode: raise SystemExit(r.returncode)
head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=repo,text=True).strip()
tree=subprocess.check_output(['git','rev-parse','HEAD^{tree}'],cwd=repo,text=True).strip()
(out/'source.json').write_text(json.dumps(dict(head=head,tree=tree,workflow_only_uncommitted=True),indent=2)+'\n')
run('ext80-evidence',['python','-O','-B','tools/verify_x87_softfloat_evidence.py'])
run('memory-evidence',['python','-O','-B','docs/evidence/p1-x87-memory-values-20261218/verify.py'])
names=['x64-x87-memory','x64-x87-memory-default','x64-x87-memory-native-oracle','x64-mmx-alu','x64-mmx-alu-default','x64-mmx-compare-pack','x64-mmx-compare-pack-default','x64-system-mmx-transfer','x64-system-mmx-transfer-default','x64-fx-controls','x64-fx-controls-default','x64-stock-isa-gate','x64-stock-isa-gate-diagnostic','x64-cmpxchg8b','x64-system-cpuid','x64-system-sse-move']
run('build',['make','-s','-j2','BUILD_DIR='+str(build)]+[str(build/n) for n in names])
for n in names:run(n,[str(build/n)])
run('ext80-oracle',['make','-s','-j2','BUILD_DIR='+str(out/'ext80'),'check-x87-softfloat-oracle'])
combined=out/'combined'
run('combined-build',['make','-s','-j2','BUILD_DIR='+str(combined),'CPPFLAGS=-Iinclude -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT','LDFLAGS=/workspace/scratch/2c4a84bc3181/integration-sse-softfloat/libskrillex-softfloat.a',str(combined/'x64-x87-memory'),str(combined/'x64-system-sse-move')])
for n in ['x64-x87-memory','x64-system-sse-move']:run('combined-'+n,[str(combined/n)])
(out/'result.json').write_text(json.dumps(dict(status='PASS',head=head,tree=tree,commands=len(records),cpuid_fpu_promoted=False,physical_execution=False),indent=2)+'\n')
