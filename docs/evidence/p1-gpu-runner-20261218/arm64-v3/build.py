#!/usr/bin/env python3
"""Qualify the upstream XORPS fix on AArch64, then build the optional GPU runner."""
from pathlib import Path
import base64,gzip,hashlib,io,json,shutil,struct,subprocess,tarfile

base=Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0')
work=base/'p1-gpu-runner-20261218-v3'
previous=base/'p1-gpu-runner-20261218-v2'
source=work/'source'
out=work/'out'
commit='790ff4938571f2befafb3424059a5637decc2fb0'
tree='c21137c3354657e94ce6ffad5981663f8b3d7de6'
parent='1b58c1f8b9fddc7788fc70e57dc2c4430202cf88'
parent_tree='5add96ab44144a9a1a7e4c7669df08044d744bd6'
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
assert len(blob)==22919 and sha(blob)=='4b977bc6b53a2c2d848630a3306b54c01027d8d9c38e2036e1771a5325d8889f'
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
tests=['x64-system-sse-move','x64-system-sse-move-default']
run('compile-simd',['make','-j2',*['build/aarch64/'+name for name in tests],'CROSS_CC='+str(compiler)])
test_records=[]
for name in tests:
 executable=source/'build/aarch64'/name
 result=run('native-'+name,['/usr/bin/qemu-aarch64','-cpu','cortex-a57',executable])
 test_records.append({'name':name,'binary_bytes':executable.stat().st_size,'binary_sha256':sha(executable.read_bytes()),'exit_code':result.returncode,'stdout_sha256':sha(result.stdout),'stderr_sha256':sha(result.stderr)})
four=['source/x64_lift.c','source/x64_lift_internal.h','source/x64_run.c','tests/x64_system_sse_move_regression.c']
native={'schema':'p1-xorps-native-simd-gate-v1','upstream_cpu_commit':cpu_commit,'integrated_source_commit':commit,'source_tree':tree,'source_bundle_sha256':sha(blob),'compiler_sha256':sha(compiler.read_bytes()),'compiler_identity':identity,'source_files':{name:sha((source/name).read_bytes()) for name in four},'qemu_aarch64_sha256':sha(Path('/usr/bin/qemu-aarch64').read_bytes()),'commands':list(records),'tests':test_records,'native_codegen_tested':True,'physical_execution':False,'guest_binary_modified':False,'scope':'AArch64-compiled regression binaries executed by qemu-aarch64 cortex-a57. No Switch or Linux guest boot claim.'}
(work/'xorps-native.json').write_text(json.dumps(native,indent=2)+'\n')

# Build the runtime only after both native SIMD gates have succeeded.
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
header=run('readelf-header',['aarch64-linux-gnu-readelf','-h',binary]).stdout.decode()
assert 'AArch64' in header
run('readelf-dynamic',['aarch64-linux-gnu-readelf','-d',binary])
launcher=out/'run-gpu-replay.sh';launcher.write_bytes((previous/'out/run-gpu-replay.sh').read_bytes());launcher.chmod(0o755)
(out/'build_gpu_runner_arm64_v3.py').write_bytes(Path(__file__).read_bytes())
assert before==state(old) and previous_before==state(previous/'source')
manifest={'schema':'p1-gpu-runner-arm64-v3','source_commit':commit,'source_tree':tree,'previous_binary_source_commit':parent,'upstream_xorps_commit':cpu_commit,'source_bundle_sha256':sha(blob),'compiler_sha256':sha(compiler.read_bytes()),'native_xorps_control':native,'base_egl_manifest_sha256':sha((egl/'runtime/MANIFEST.json').read_bytes()),'base_virgl_manifest_sha256':sha((virgl/'runtime/MANIFEST.json').read_bytes()),'original_checkout_unchanged':True,'previous_gpu_checkout_unchanged':True,'original_checkout':before['head'],'upstream_renderer_modified':False,'guest_modified':False,'physical_execution':False,'controls_scope':'Native SIMD regression, private ARM64 loader startup and synthetic x86 serial stub under qemu-aarch64; no EGL device/GPU or Linux boot claim.','commands':records,'files':{p.name:{'bytes':p.stat().st_size,'sha256':sha(p.read_bytes())} for p in sorted(out.iterdir()) if p.is_file()}}
(out/'MANIFEST.json').write_text(json.dumps(manifest,indent=2)+'\n')
stream=io.BytesIO()
with tarfile.open(fileobj=stream,mode='w') as archive:
 for path in sorted(out.iterdir()):
  payload=path.read_bytes();item=tarfile.TarInfo(path.name);item.size=len(payload);item.mtime=0;item.mode=0o755 if path in (binary,launcher) else 0o644;archive.addfile(item,io.BytesIO(payload))
package=gzip.compress(stream.getvalue(),mtime=0)
archive_path=work/'gpu-runner-arm64-addon.tar.gz';archive_path.write_bytes(package)
receipt={'archive':str(archive_path),'bytes':len(package),'sha256':sha(package),'source_commit':commit,'source_tree':tree,'upstream_xorps_commit':cpu_commit,'binary_bytes':binary.stat().st_size,'binary_sha256':sha(binary.read_bytes()),'manifest_sha256':sha((out/'MANIFEST.json').read_bytes()),'qemu_native_serial_control':True,'qemu_native_xorps_gates':2,'physical_execution':False,'linux_boot':False}
(work/'bundle-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(json.dumps(receipt))
