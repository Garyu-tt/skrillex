from pathlib import Path
import subprocess, json, time, hashlib,re
repo=Path('/workspace/scratch/36b210e80f6e/skrillex');out=Path(__file__).resolve().parent;build=out/'build';records=[]
def run(name,argv):
 t=time.monotonic()
 with (out/(name+'.stdout')).open('wb') as stdout,(out/(name+'.stderr')).open('wb') as stderr:r=subprocess.run(argv,cwd=repo,stdout=stdout,stderr=stderr)
 record=dict(name=name,argv=argv,returncode=r.returncode,seconds=time.monotonic()-t)
 for stream in ('stdout','stderr'):record[stream+'_sha256']=hashlib.sha256((out/(name+'.'+stream)).read_bytes()).hexdigest()
 records.append(record);(out/'commands.json').write_text(json.dumps(records,indent=2)+'\n');print(name,r.returncode,flush=True)
 if r.returncode:raise SystemExit(r.returncode)
head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=repo,text=True).strip();tree=subprocess.check_output(['git','rev-parse','HEAD^{tree}'],cwd=repo,text=True).strip()
(out/'source.json').write_text(json.dumps(dict(head=head,tree=tree),indent=2)+'\n')
run('component-evidence',['python','-O','-B','docs/evidence/p1-mmx-shift-multiply-20261218/verify.py'])
names=['x64-mmx-shift-multiply','x64-mmx-shift-multiply-default','x64-mmx-shift-multiply-sse','x64-system-sse-move','x64-x87-memory','x64-mmx-alu','x64-mmx-compare-pack']
run('build',['make','-s','-j2','BUILD_DIR='+str(build)]+[str(build/n) for n in names])
for n in names:run(n,[str(build/n)])
comparisons=[]
for profile,flags in [('default',[]),('track',['-DSKR_DIAGNOSTIC_TRACK_OS_XMM']),('track-sse',['-DSKR_DIAGNOSTIC_TRACK_OS_XMM','-DSKR_DIAGNOSTIC_SSE_SOFTFLOAT'])]:
 values=[]
 for side,header in [('base',out/'before-x64-lift-internal.h'),('candidate',repo/'source/x64_lift_internal.h')]:
  pp=subprocess.check_output(['cc','-E','-P','-I'+str(repo/'include'),'-I'+str(repo/'source')]+flags+['-x','c',str(header)],cwd=repo,text=True)
  enum=re.search(r'typedef enum SkrX64SystemOpcode \{(.*?)\} SkrX64SystemOpcode',pp,re.S).group(1)
  symbols=re.findall(r'\bSKR_X64_SYSTEM_[A-Z0-9_]+\b',enum)
  source='#include "'+str(header)+'"\n#include <stdio.h>\nint main(void){\n'+''.join('printf("'+n+'=%u\\n",(unsigned)'+n+');\n' for n in symbols)+'return 0;}\n'
  c=out/('enum-'+profile+'-'+side+'.c');c.write_text(source);exe=out/('enum-'+profile+'-'+side)
  run('enum-build-'+profile+'-'+side,['cc','-I'+str(repo/'include'),'-I'+str(repo/'source')]+flags+[str(c),'-o',str(exe)])
  run('enum-run-'+profile+'-'+side,[str(exe)])
  text=(out/('enum-run-'+profile+'-'+side+'.stdout')).read_text();values.append(dict((n,int(v))for n,v in (line.split('=') for line in text.splitlines())))
 before,after=values
 if any(after.get(n)!=v for n,v in before.items()):raise SystemExit('enum changed '+profile)
 if set(after)-set(before)!=(set() if profile=='default' else {'SKR_X64_SYSTEM_MMX_SHIFT_IMMEDIATE'}):raise SystemExit('enum set delta '+profile)
 comparisons.append(dict(profile=profile,existing=len(before),preserved=True,new={n:v for n,v in after.items() if n not in before}))
(out/'enum-identity.json').write_text(json.dumps(comparisons,indent=2)+'\n')
(out/'result.json').write_text(json.dumps(dict(status='PASS',head=head,tree=tree,commands=len(records),cpuid_mmx_promoted=False,physical_execution=False,enum_profiles=comparisons),indent=2)+'\n')
