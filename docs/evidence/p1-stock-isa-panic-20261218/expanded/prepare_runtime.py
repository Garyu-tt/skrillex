#!/usr/bin/env python3
from pathlib import Path
import base64, hashlib, json, os, shutil, subprocess, sys, tarfile, time, traceback
D=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-expanded-01')
OLD=Path('/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01')
PREV=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-capture-01')
def sha(path):
 h=hashlib.sha256()
 with Path(path).open('rb') as f:
  for b in iter(lambda:f.read(4*1024**2),b''):h.update(b)
 return h.hexdigest()
def write(name,data):
 with (D/name).open('x') as f:json.dump(data,f,indent=2);f.write('\n')
start=time.monotonic()
try:
 package=base64.b64decode((D/'runtime-package.base64').read_bytes(),validate=True)
 assert hashlib.sha256(package).hexdigest()=='c59c6c79327f39a8a822eeef19dea6d0be0c7a419bb0d628ff08f6bf2d425cb1'
 with (D/'runtime-package.tar.gz').open('xb') as f:f.write(package)
 with tarfile.open(D/'runtime-package.tar.gz') as t:t.extractall(D,filter='data')
 runtime=D/'runtime'
 manifest=json.loads((runtime/'source-manifest.json').read_text())
 assert manifest['source_commit']=='f393c2468a791dbaf3c8d740eebcc2539623e246'
 assert sha(runtime/'source.tar.gz')==manifest['source_archive_sha256']
 source=runtime/'source';source.mkdir()
 with tarfile.open(runtime/'source.tar.gz') as t:t.extractall(source,filter='data')
 assert {str(p.relative_to(source)) for p in source.rglob('*') if p.is_file()}==set(manifest['files'])
 for name,pin in manifest['files'].items():assert sha(source/name)==pin['sha256']
 (runtime/'lib').mkdir()
 pins={'libvirglrenderer.so.1':'4f04de4a5ea194d99ad1f2031ad0088931cc29fc3be991e0890757fe0edd5ac3',
       'libslirp.so.0':'12ee83fb069a5be30b9e450f69a5e07eec4861f2e9b574c46a4052f086c341f3',
       'libzstd.so.1':'2b6086dc619ad12d716a5a6a6cec162b7ff9a71bd772b1d07b51751c503afefd'}
 libraries={}
 for name,digest in pins.items():
  origin=PREV/'runtime/lib'/name
  assert sha(origin)==digest
  shutil.copy2(origin,runtime/'lib'/name)
  assert sha(runtime/'lib'/name)==digest
  libraries[name]={'source':str(origin),'sha256':digest}
 runner=runtime/'bin/ld16-reference-software-capture'
 assert sha(runner)=='189588fae7a70306c105f5ec7202c60f575c502c223721259de92b939c9bab85'
 write('unpack-receipt.json',{'package_sha256':sha(D/'runtime-package.tar.gz'),
  'source_commit':manifest['source_commit'],'source_tree':manifest['source_tree'],
  'source_files_verified':len(manifest['files']),'libraries':libraries,'binary_sha256':sha(runner)})
 env=dict(os.environ)
 for key in ['LD_PRELOAD','LD_AUDIT','DISPLAY','WAYLAND_DISPLAY']:env.pop(key,None)
 env.update(json.loads((OLD/'run-plan.json').read_text())['environment'])
 env['LD_LIBRARY_PATH']=str(runtime/'lib')+':'+env['LD_LIBRARY_PATH']
 check=subprocess.run([str(runner)],env=env,capture_output=True,timeout=10)
 (D/'cli-load.stdout').write_bytes(check.stdout);(D/'cli-load.stderr').write_bytes(check.stderr)
 assert check.returncode==2 and all(x in check.stderr for x in [b'--code-fingerprint',b'--disk-zstd=',b'--disk-cow'])
 write('cli-load-result.json',{'exit_code':check.returncode,'whole_guest_started':False,
  'code_fingerprint_option_present':True,'environment':{k:env[k] for k in ['LD_LIBRARY_PATH','LIBGL_ALWAYS_SOFTWARE','GALLIUM_DRIVER']},
  'binary_sha256':sha(runner)})
 assert shutil.disk_usage(D).free >= 8*1024**3, 'Insufficient free space before fresh disk copy'
 (D/'inputs').mkdir()
 expanded=Path('/srv/mirbi/memory/projects/p1-proshka-20261218/initramfs-expansion-01/stock-output-01')
 for filename in ['initrd.expanded.cpio','manifest.json']:
  dst=D/'inputs'/('initrd-expansion-manifest.json' if filename=='manifest.json' else filename)
  with (expanded/filename).open('rb') as inp,dst.open('xb') as dest:shutil.copyfileobj(inp,dest)
  os.chmod(dst,0o400)
 assert sha(D/'inputs/initrd.expanded.cpio')=='fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874'
 source_disk=OLD/'inputs/ubuntu-desktop.ext4'
 new_disk=D/'inputs/ubuntu-desktop.ext4'
 cmd=['cp','--reflink=auto','--sparse=always','--no-clobber',str(source_disk),str(new_disk)]
 copied=subprocess.run(cmd,capture_output=True,text=True,timeout=120)
 assert copied.returncode==0,(copied.returncode,copied.stderr)
 with new_disk.open('rb') as copied_file:os.fsync(copied_file.fileno())
 assert source_disk.stat().st_ino!=new_disk.stat().st_ino
 write('disk-copy-receipt.json',{'argv':cmd,'exit_code':copied.returncode,
   'stdout':copied.stdout,'stderr':copied.stderr,'source_inode':source_disk.stat().st_ino,
   'new_inode':new_disk.stat().st_ino,'bytes':new_disk.stat().st_size,'host_copy_fsynced':True,
   'hash_check':'plan maker and supervisor independently verify exact pinned SHA before run'})
 p=subprocess.run([sys.executable,str(D/'prepare_only.py')],capture_output=True,text=True,timeout=300)
 write('runtime-preparation-result.json',{'exit_code':p.returncode,'stdout':p.stdout,
    'stderr':p.stderr,'seconds':time.monotonic()-start,'original_run_untouched':True,'whole_guest_started':False})
 assert p.returncode==0,(p.returncode,p.stderr)
 print(p.stdout,flush=True)
except BaseException:
 (D/'runtime-preparation-traceback.txt').write_text(traceback.format_exc())
 raise
