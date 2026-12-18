#!/usr/bin/env python3
"""Build the exact optional GPU runner using preserved CPU/runtime inputs."""
from pathlib import Path
import base64, gzip, hashlib, io, json, shutil, struct, subprocess, tarfile

base = Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0')
work = base / 'p1-gpu-runner-20261218-v2'
previous = base / 'p1-gpu-runner-20261218-v1'
source = work / 'source'
out = work / 'out'
commit = '1b58c1f8b9fddc7788fc70e57dc2c4430202cf88'
tree = '5add96ab44144a9a1a7e4c7669df08044d744bd6'
virgl = base / 'p1-host-virgl-probe-20261218-v1/build-v1'
egl = base / 'p1-host-egl-probe-20261218-v1/build-v2'
old = base.parent / 'skrillex'

def sha(b): return hashlib.sha256(b).hexdigest()
def git(path, *args):
    return subprocess.check_output(['git', '-C', str(path), *args], text=True).strip()

out.mkdir()
before = {'head':git(old, 'rev-parse', 'HEAD'), 'status':git(old, 'status', '--porcelain')}
bundle = previous / 'source.bundle'
blob = bundle.read_bytes()
assert sha(blob) == '21c4ecb8785ae19b1e55088fafe4326c4ce941c6c4d56b915242acb3376ba36a'
clc_bundle = previous / 'clc.bundle'
clc_blob = clc_bundle.read_bytes()
assert sha(clc_blob) == '68228b1f867ea1bbcd1bb66236341751caf26f4f554acd3a19e2583c292027e4'
fix_bundle = work / 'posix.bundle'
fix_blob = base64.b64decode((work/'posix.0000').read_bytes())
assert sha(fix_blob) == '3c9bf23c3cfbbf97506326886f4d0d0a73a00f1ef729153e17e0300768a79043'
fix_bundle.write_bytes(fix_blob)
inputs = [
    ('p1-cpu-a6a743/source-v2.bundle', '2749c41f6b927a0b946730044076806147e5684d9b740534e027ee61006507eb'),
    ('p1-movhlps-a6a743/source.bundle', 'cfe9fe142400d7b755b5ca95a9684c0022ea0b9b6a22596e05ce1a8af53496cf'),
    ('p1-alpine-vector-a6a743/source.bundle', '3061583c28d4ec4c48c733dc42e57375601ee1812a3feff8df34c6f4c540f7cb'),
    ('p1-alpine-movd-a6a743/source.bundle', '7df64f769e403e829a2b1f000eefd1f988e534a1640de2c7c542ed0dd4ba3e76'),
    ('p1-alpine-rep-ret-a6a743/source.bundle', '204e7bd38d86db1dc3b3db045dd1f7d92aa52158ec13f1ac1e3f427bc5d9188d'),
    ('p1-alpine-movaps-a6a743/source.bundle', 'fe00006536e7442ebbeb63f5a2251295d5eddfb44559250d65b4cfe1e9318fab'),
    (str(bundle.relative_to(base)), sha(blob)),
    (str(clc_bundle.relative_to(base)), sha(clc_blob)),
    (str(fix_bundle.relative_to(base)), sha(fix_blob)),
]
subprocess.run(['git', 'clone', '--shared', '--no-checkout', str(old), str(source)], check=True)
for path, digest in inputs:
    path = base / path
    assert sha(path.read_bytes()) == digest, str(path)
    subprocess.run(['git', '-C', str(source), 'fetch', str(path), 'HEAD'], check=True)
subprocess.run(['git', '-C', str(source), 'checkout', '--detach', commit], check=True)
assert git(source, 'rev-parse', 'HEAD') == commit and git(source, 'rev-parse', 'HEAD^{tree}') == tree
assert not git(source, 'status', '--porcelain')
assert sha((egl/'runtime/MANIFEST.json').read_bytes()) == '291a18b933acdbf02c42d598e1116c8f2f7517a5ea991c2b887efe6048850c9d'
assert sha((virgl/'runtime/MANIFEST.json').read_bytes()) == 'b3a19ac28524ccdde20dd3fbfa3cc38fdc159139179967923ae0306074ba1f87'
compiler = Path('/usr/bin/aarch64-linux-gnu-gcc')
assert sha(compiler.read_bytes()) == '50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603'
records = []
def run(name, args, expected=0, timeout=150):
    args = [str(x) for x in args]
    result = subprocess.run(args, cwd=source, capture_output=True, timeout=timeout)
    (work/(name+'.stdout')).write_bytes(result.stdout)
    (work/(name+'.stderr')).write_bytes(result.stderr)
    records.append({'name':name, 'argv':args, 'exit_code':result.returncode,
        'stdout_sha256':sha(result.stdout), 'stderr_sha256':sha(result.stderr)})
    assert result.returncode == expected, (name,result.returncode,result.stdout.decode(errors='replace'),result.stderr.decode(errors='replace'))
    return result

upstream = next((virgl/'source').glob('virglrenderer-*'))
includes = [virgl/'dependencies/usr/include', egl/'include', upstream/'src', virgl/'build/src']
libs = [virgl/'runtime/lib/libvirglrenderer.so.1', virgl/'runtime/lib/libepoxy.so.0',
        '-Wl,-rpath-link,'+str(virgl/'runtime/lib'), '-Wl,-rpath-link,'+str(egl/'runtime/lib')]
command = ['make', '-j2', 'build/aarch64/ld16-fixed-replay-gpu-virgl', 'CROSS_CC='+str(compiler),
           'VIRGL_CPPFLAGS='+' '.join('-I'+str(p) for p in includes),
           'VIRGL_LDLIBS='+' '.join(str(p) for p in libs)]
run('compile-runner', command)
clc_control = json.loads((previous/'clc-native.json').read_text())
assert clc_control['exit_code'] == 0
assert sha((previous/'source/build/aarch64/x64-carry').read_bytes()) == clc_control['binary_sha256']
assert subprocess.check_output(['git','-C',str(source),'diff','675a57c66387e209f2a2d90806f9c6674ee8e06e',commit,'--','source/x64_lift.c','tests/x64_carry_regression.c']) == b''
binary = out/'ld16-fixed-replay-gpu-virgl'
shutil.copyfile(source/'build/aarch64/ld16-fixed-replay-gpu-virgl', binary)
binary.chmod(0o755)
loader = ['/usr/bin/qemu-aarch64', '-cpu', 'cortex-a57', egl/'runtime/lib/ld-linux-aarch64.so.1',
          '--inhibit-cache', '--library-path', str(virgl/'runtime/lib')+':'+str(egl/'runtime/lib'), binary]
run('qemu-loader-startup', loader+['--invalid-option'], 2)
kernel = work/'synthetic-bzImage'; initrd = work/'synthetic-initrd'
data = bytearray(4096)
for offset, form, value in [(0x1f1,'B',4),(0x1f4,'I',96),(0x1fe,'H',0xaa55),
    (0x206,'H',0x20f),(0x211,'B',1),(0x22c,'I',0x7fffffff),(0x230,'I',0x200000),
    (0x234,'B',1),(0x236,'H',1),(0x258,'Q',0x1000000),(0x260,'I',0x200000)]:
    struct.pack_into('<'+form,data,offset,value)
data[0x200:0x206] = b'\xeb\x6aHdrS'
code = bytes.fromhex('ba f8 03 00 00 8b 86 28 02 00 00 8a 00 ee 8b 86 18 02 00 00 8a 00 ee f4')
data[3072:3072+len(code)] = code
kernel.write_bytes(data); initrd.write_bytes(b'I')
control = run('qemu-native-serial-control', loader+[kernel,initrd,'32','1000','native'],3)
assert control.stdout == b'cI' and b'host_gpu' not in control.stderr
header = run('readelf-header', ['aarch64-linux-gnu-readelf','-h',binary]).stdout.decode()
assert 'AArch64' in header
run('readelf-dynamic', ['aarch64-linux-gnu-readelf','-d',binary])
launcher = out/'run-gpu-replay.sh'
launcher.write_text('''#!/bin/sh
set -eu
test "$#" -ge 2
runner_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
egl_dir=$1
virgl_dir=$2
shift 2
case "$egl_dir:$virgl_dir" in /*:/*) ;; *) echo "Both qualified runtime paths must be absolute" >&2; exit 2 ;; esac
test -r "$egl_dir/MANIFEST.json"
test -r "$virgl_dir/MANIFEST.json"
unset LD_PRELOAD LD_AUDIT
export __EGL_VENDOR_LIBRARY_FILENAMES="$egl_dir/nvidia.json"
exec "$egl_dir/lib/ld-linux-aarch64.so.1" --inhibit-cache --library-path "$virgl_dir/lib:$egl_dir/lib" "$runner_dir/ld16-fixed-replay-gpu-virgl" "$@"
''')
launcher.chmod(0o755)
(out/'build_gpu_runner_arm64_v2.py').write_bytes(Path(__file__).read_bytes())
after = {'head':git(old,'rev-parse','HEAD'),'status':git(old,'status','--porcelain')}
assert before == after
manifest = {'schema':'p1-gpu-runner-arm64-v2','source_commit':commit,'source_tree':tree,
    'source_bundle_sha256':sha(blob),'clc_bundle_sha256':sha(clc_blob),
    'compiler_sha256':sha(compiler.read_bytes()),
    'native_clc_control':clc_control,
    'posix_fix_bundle_sha256':sha(fix_blob),
    'base_egl_manifest_sha256':sha((egl/'runtime/MANIFEST.json').read_bytes()),
    'base_virgl_manifest_sha256':sha((virgl/'runtime/MANIFEST.json').read_bytes()),
    'inputs':inputs,'original_checkout_unchanged':True,'original_checkout':before['head'],
    'upstream_modified':False,'guest_modified':False,'physical_execution':False,
    'controls_scope':'ARM64 private-loader startup and a synthetic x86 serial stub under qemu-aarch64; no EGL device/GPU or Linux boot claim.',
    'commands':records,'files':{p.name:{'bytes':p.stat().st_size,'sha256':sha(p.read_bytes())} for p in sorted(out.iterdir()) if p.is_file()}}
(out/'MANIFEST.json').write_text(json.dumps(manifest,indent=2)+'\n')
stream = io.BytesIO()
with tarfile.open(fileobj=stream,mode='w') as archive:
    for path in sorted(out.iterdir()):
        payload=path.read_bytes(); item=tarfile.TarInfo(path.name); item.size=len(payload); item.mtime=0
        item.mode=0o755 if path in (binary,launcher) else 0o644
        archive.addfile(item,io.BytesIO(payload))
package = gzip.compress(stream.getvalue(),mtime=0)
archive_path = work/'gpu-runner-arm64-addon.tar.gz';archive_path.write_bytes(package)
receipt = {'archive':str(archive_path),'bytes':len(package),'sha256':sha(package),
    'source_commit':commit,'source_tree':tree,'binary_bytes':binary.stat().st_size,
    'binary_sha256':sha(binary.read_bytes()),'manifest_sha256':sha((out/'MANIFEST.json').read_bytes()),
    'qemu_native_serial_control':True,'qemu_native_clc_exit':0,
    'physical_execution':False,'linux_boot':False}
(work/'bundle-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(json.dumps(receipt))
