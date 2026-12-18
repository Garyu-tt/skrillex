#!/usr/bin/env python3
"""Build the exact explicit-budget delta and qualify native CLI/accounting bounds."""
from pathlib import Path
import base64,gzip,hashlib,io,json,shutil,struct,subprocess,tarfile

base=Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0')
work=base/'p1-gpu-runner-20261218-v4'
previous=base/'p1-gpu-runner-20261218-v3'
source=work/'source'
out=work/'out'
commit='21b728b47f07727f33c2a799ab14de048d9faad5'
tree='4e3317f5917c90839a5a02aed7ae626ab86c053e'
parent='790ff4938571f2befafb3424059a5637decc2fb0'
parent_tree='c21137c3354657e94ce6ffad5981663f8b3d7de6'
cpu_commit='8fb6a41363092ca54adc783cc83ede4307f07125'
virgl=base/'p1-host-virgl-probe-20261218-v1/build-v1'
egl=base/'p1-host-egl-probe-20261218-v1/build-v2'
old=base.parent/'skrillex'
def sha(b):return hashlib.sha256(b).hexdigest()
def git(path,*args):return subprocess.check_output(['git','-C',str(path),*args],text=True).strip()
def state(path):return {'head':git(path,'rev-parse','HEAD'),'status':git(path,'status','--porcelain')}
out.mkdir()
before=state(old);previous_before=state(previous/'source')
assert previous_before['head']==parent and git(previous/'source','rev-parse','HEAD^{tree}')==parent_tree
assert not previous_before['status']
blob=base64.b64decode(b''.join(p.read_bytes() for p in sorted(work.glob('source.[0-9][0-9][0-9][0-9]'))))
assert len(blob)==4557 and sha(blob)=='377b00dd83c4e43a08991cc2798ec5fb7ea18998217b8ca9a3aad9a002ef3047'
bundle=work/'source.bundle';bundle.write_bytes(blob)
subprocess.run(['git','clone','--shared','--no-checkout',str(previous/'source'),str(source)],check=True)
subprocess.run(['git','-C',str(source),'fetch',str(bundle),'HEAD'],check=True)
subprocess.run(['git','-C',str(source),'checkout','--detach',commit],check=True)
assert git(source,'rev-parse','HEAD')==commit and git(source,'rev-parse','HEAD^{tree}')==tree
assert not git(source,'status','--porcelain')
assert sha((egl/'runtime/MANIFEST.json').read_bytes())=='291a18b933acdbf02c42d598e1116c8f2f7517a5ea991c2b887efe6048850c9d'
assert sha((virgl/'runtime/MANIFEST.json').read_bytes())=='b3a19ac28524ccdde20dd3fbfa3cc38fdc159139179967923ae0306074ba1f87'
compiler=Path('/usr/bin/aarch64-linux-gnu-gcc')
assert sha(compiler.read_bytes())=='50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603'
records=[]
def run(name,args,expected=0,timeout=180):
 args=[str(x) for x in args]
 result=subprocess.run(args,cwd=source,capture_output=True,timeout=timeout)
 (work/(name+'.stdout')).write_bytes(result.stdout)
 (work/(name+'.stderr')).write_bytes(result.stderr)
 records.append({'name':name,'argv':args,'exit_code':result.returncode,'stdout_sha256':sha(result.stdout),'stderr_sha256':sha(result.stderr)})
 assert result.returncode==expected,(name,result.returncode,result.stdout.decode(errors='replace'),result.stderr.decode(errors='replace'))
 return result
identity=run('compiler-identity',[compiler,'--version']).stdout.decode()
# The source delta changes only host budget policy; prior CPU qualification is immutable.
native=json.loads((previous/'xorps-native.json').read_text())
assert native['integrated_source_commit']==parent
for name,digest in native['source_files'].items():assert sha((source/name).read_bytes())==digest
(work/'xorps-native-reused.json').write_bytes((previous/'xorps-native.json').read_bytes())
(source/'build/aarch64').mkdir(parents=True,exist_ok=True)
budget_test=source/'build/aarch64/linux-replay-budget'
run('compile-budget',[compiler,'-std=c11','-O2','-Wall','-Wextra','-Werror','-pedantic','-static','tests/linux_replay_budget.c','-o',budget_test])
run('native-budget-accounting',['/usr/bin/qemu-aarch64','-cpu','cortex-a57',budget_test])

# Build only after the native checked-accounting gate has succeeded.
upstream=next((virgl/'source').glob('virglrenderer-*'))
includes=[virgl/'dependencies/usr/include',egl/'include',upstream/'src',virgl/'build/src']
libs=[virgl/'runtime/lib/libvirglrenderer.so.1',virgl/'runtime/lib/libepoxy.so.0','-Wl,-rpath-link,'+str(virgl/'runtime/lib'),'-Wl,-rpath-link,'+str(egl/'runtime/lib')]
run('compile-runner',['make','-j2','build/aarch64/ld16-fixed-replay-gpu-virgl','CROSS_CC='+str(compiler),'VIRGL_CPPFLAGS='+' '.join('-I'+str(p) for p in includes),'VIRGL_LDLIBS='+' '.join(str(p) for p in libs)])
binary=out/'ld16-fixed-replay-gpu-virgl';shutil.copyfile(source/'build/aarch64/ld16-fixed-replay-gpu-virgl',binary);binary.chmod(0o755)
loader=['/usr/bin/qemu-aarch64','-cpu','cortex-a57',egl/'runtime/lib/ld-linux-aarch64.so.1','--inhibit-cache','--library-path',str(virgl/'runtime/lib')+':'+str(egl/'runtime/lib'),binary]
run('qemu-loader-startup',loader+['--invalid-option'],2)
kernel=work/'synthetic-bzImage';initrd=work/'synthetic-initrd'
data=bytearray(4096)
for offset,form,value in [(0x1f1,'B',4),(0x1f4,'I',96),(0x1fe,'H',0xaa55),(0x206,'H',0x20f),(0x211,'B',1),(0x22c,'I',0x7fffffff),(0x230,'I',0x200000),(0x234,'B',1),(0x236,'H',1),(0x258,'Q',0x1000000),(0x260,'I',0x200000)]:
 struct.pack_into('<'+form,data,offset,value)
data[0x200:0x206]=b'\xeb\x6aHdrS'
code=bytes.fromhex('ba f8 03 00 00 8b 86 28 02 00 00 8a 00 ee 8b 86 18 02 00 00 8a 00 ee f4')
data[3072:3072+len(code)]=code;kernel.write_bytes(data);initrd.write_bytes(b'I')
control=run('qemu-native-serial-control',loader+[kernel,initrd,'32','1000','native'],3)
assert control.stdout==b'cI' and b'host_gpu' not in control.stderr
for index,options in enumerate([['--extended-boot-budget'],['--max-calls=1100000','--extended-boot-budget'],['--extended-boot-budget','--max-calls=1100000']]):
 result=run('native-extended-'+str(index),loader+[kernel,initrd,'32','8000000000','native']+options,3)
 assert result.stdout==b'cI' and b'requested=8000000000 max-calls=1100000' in result.stderr
 assert b'stop=guest halted until an eligible interrupt' in result.stderr
for index,options in enumerate([['8000000000','native'],['8000000001','native','--extended-boot-budget'],['1000','native','--extended-boot-budget','--max-calls=1100001'],['1000','native','--extended-boot-budget','--extended-boot-budget'],['18446744073709551616','native','--extended-boot-budget']]):
 result=run('native-rejected-'+str(index),loader+[kernel,initrd,'32']+options,2)
 assert result.stdout==b'' and b'Usage:' in result.stderr
header=run('readelf-header',['aarch64-linux-gnu-readelf','-h',binary]).stdout.decode()
assert 'AArch64' in header
run('readelf-dynamic',['aarch64-linux-gnu-readelf','-d',binary])
launcher=out/'run-gpu-replay.sh';launcher.write_bytes((previous/'out/run-gpu-replay.sh').read_bytes());launcher.chmod(0o755)
(out/'build_gpu_runner_arm64_v4.py').write_bytes(Path(__file__).read_bytes())
assert before==state(old) and previous_before==state(previous/'source')
manifest={'schema':'p1-gpu-runner-arm64-v4','source_commit':commit,'source_tree':tree,'previous_binary_source_commit':parent,'upstream_xorps_commit':cpu_commit,'source_bundle_sha256':sha(blob),'compiler_sha256':sha(compiler.read_bytes()),'native_xorps_control':native,'base_egl_manifest_sha256':sha((egl/'runtime/MANIFEST.json').read_bytes()),'base_virgl_manifest_sha256':sha((virgl/'runtime/MANIFEST.json').read_bytes()),'original_checkout_unchanged':True,'previous_gpu_checkout_unchanged':True,'original_checkout':before['head'],'upstream_renderer_modified':False,'guest_modified':False,'physical_execution':False,'controls_scope':'Native 64-bit budget accounting, explicit extended CLI bounds and synthetic x86 serial stub under qemu-aarch64; prior XORPS qualification reused byte-exact. No EGL device/GPU or Linux boot claim.','commands':records,'files':{p.name:{'bytes':p.stat().st_size,'sha256':sha(p.read_bytes())} for p in sorted(out.iterdir()) if p.is_file()}}
(out/'MANIFEST.json').write_text(json.dumps(manifest,indent=2)+'\n')
stream=io.BytesIO()
with tarfile.open(fileobj=stream,mode='w') as archive:
 for path in sorted(out.iterdir()):
  payload=path.read_bytes();item=tarfile.TarInfo(path.name);item.size=len(payload);item.mtime=0;item.mode=0o755 if path in (binary,launcher) else 0o644;archive.addfile(item,io.BytesIO(payload))
package=gzip.compress(stream.getvalue(),mtime=0)
archive_path=work/'gpu-runner-arm64-addon.tar.gz';archive_path.write_bytes(package)
receipt={'archive':str(archive_path),'bytes':len(package),'sha256':sha(package),'source_commit':commit,'source_tree':tree,'upstream_xorps_commit':cpu_commit,'binary_bytes':binary.stat().st_size,'binary_sha256':sha(binary.read_bytes()),'manifest_sha256':sha((out/'MANIFEST.json').read_bytes()),'qemu_native_serial_control':True,'qemu_native_xorps_reused':True,'native_extended_boot_controls':True,'physical_execution':False,'linux_boot':False}
(work/'bundle-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(json.dumps(receipt))
