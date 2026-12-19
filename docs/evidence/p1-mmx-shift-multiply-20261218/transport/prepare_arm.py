import pathlib,subprocess,hashlib,json,shlex,tarfile,io,base64,gzip
R=pathlib.Path('/workspace/scratch/2c4a84bc3181/skrillex-mmx-shift-multiply');D=pathlib.Path(__file__).resolve().parent
base='d23e3cb74a629ce729bf29cd77a2f1601e5f2e44';candidate='9a09d1d8d16ff7a30b3bb8964fd94b97899795e4';donor='f393c2468a791dbaf3c8d740eebcc2539623e246'
def git(*args):return subprocess.check_output(['git',*args],cwd=R)
def sha(b):return hashlib.sha256(b).hexdigest()
freeze=json.loads((D/'source-freeze.json').read_text())
paths=set(freeze['files'])
for directory in ['include','source','third_party/bochs-softfloat3e']:
 for name in git('ls-files',directory).decode().splitlines():
  if directory=='source' and not name.endswith('.h'):continue
  paths.add(name)
for target in ['x64-mmx-shift-multiply-sse','x64-system-sse-move','x64-sse-softfloat','x64-mmx-alu','x64-mmx-compare-pack']:
 command=['make','-n','BUILD_DIR='+str(D/'dry-inputs'),str(D/'dry-inputs'/target)]
 output=subprocess.check_output(command,cwd=R,text=True)
 for line in output.splitlines():
  for token in shlex.split(line):
   if token.endswith(('.c','.cc','.h')) and (R/token).is_file():paths.add(token)
paths.update(['Makefile','tools/build/x86_softfloat.mk','tools/build/x86_sse_softfloat.mk','tools/verify_softfloat_vendor.py','tests/fixtures/p0_busybox_strcmp.h','tests/fixtures/mmx_imm8_cases.h','tests/fixtures/x64_sse_softfloat_sha256.txt'])
paths=sorted(paths)
all_base=set(git('ls-tree','-r','--name-only',base).decode().splitlines())
all_donor=set(git('ls-tree','-r','--name-only',donor).decode().splitlines())
baseline_files={p:sha(git('show',base+':'+p)) for p in paths if p in all_base}
files={p:sha((R/p).read_bytes()) for p in paths}
for p,expected in freeze['files'].items():assert files[p]==expected,p
for name,a,b in [('baseline',donor,base),('candidate',base,candidate)]:
 data=git('diff','--binary',a,b,'--',*paths);(D/(name+'.patch')).write_bytes(data)
manifest={**freeze,'schema':'mmx-shift-multiply-arm-input-v1','donor_commit':donor,'donor_tree':'a3a37993b2203f63f440b75341591e6fed73adf5','donor_directory':'p1-integrated-runtime-proshka-20261218-v3/source','base_input_mode':'Selected complete compile/header/vendor inputs reconstructed in isolated clones; unrelated baseline files are not claimed to match the logical Git base tree','baseline_files':baseline_files,'files':files,'review_files':freeze['files'],'baseline_patch_sha256':sha((D/'baseline.patch').read_bytes()),'candidate_patch_sha256':sha((D/'candidate.patch').read_bytes())}
(D/'arm-input-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'build_input_files':len(files),'base_files':len(baseline_files),'baseline_patch_bytes':(D/'baseline.patch').stat().st_size,'candidate_patch_bytes':(D/'candidate.patch').stat().st_size}))
