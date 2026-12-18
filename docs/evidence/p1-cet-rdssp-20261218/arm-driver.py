from pathlib import Path
import subprocess,json,hashlib,time,traceback
D=Path(__file__).resolve().parent
S=D/'source'
manifest=json.loads((D/'manifest.json').read_text())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(name,argv):
 start=time.monotonic()
 with (D/(name+'.stdout')).open('wb') as out,(D/(name+'.stderr')).open('wb') as err:
  result=subprocess.run([str(x) for x in argv],cwd=S,stdout=out,stderr=err,timeout=120)
 record={'argv':[str(x) for x in argv],'exit_code':result.returncode,'seconds':time.monotonic()-start}
 (D/(name+'.json')).write_text(json.dumps(record,indent=2)+'\n')
 if result.returncode:raise RuntimeError(name+': '+str(result.returncode))
 return record
record={'base':manifest['base'],'physical_execution':False}
try:
 assert subprocess.check_output(['git','rev-parse','HEAD'],cwd=S,text=True).strip()==manifest['base']
 assert not subprocess.check_output(['git','status','--porcelain'],cwd=S,text=True)
 assert sha(D/'patch.diff')==manifest['patch_sha256']
 run('apply-check',['git','apply','--check',D/'patch.diff'])
 run('apply',['git','apply',D/'patch.diff'])
 for name,digest in manifest['files'].items():assert sha(S/name)==digest,name
 record['source_files']=manifest['files']
 record['compiler_version']=subprocess.check_output(['/usr/bin/aarch64-linux-gnu-gcc','--version'],text=True)
 record['qemu_version']=subprocess.check_output(['/usr/bin/qemu-aarch64','--version'],text=True)
 record['build']=run('build',['make','-j2','build/aarch64/x64-cet-disabled','CFLAGS=-O2 -mcpu=cortex-a57 -mno-outline-atomics'])
 record['run']=run('run',['/usr/bin/qemu-aarch64','-cpu','cortex-a57',S/'build/aarch64/x64-cet-disabled'])
 record['binary_sha256']=sha(S/'build/aarch64/x64-cet-disabled')
 record['source_unchanged']=all(sha(S/name)==digest for name,digest in manifest['files'].items())
 assert record['source_unchanged']
 record['passed']=True
except BaseException:
 record['passed']=False
 record['traceback']=traceback.format_exc()
finally:
 (D/'qualification.json').write_text(json.dumps(record,indent=2)+'\n')
 print(json.dumps(record),flush=True)
