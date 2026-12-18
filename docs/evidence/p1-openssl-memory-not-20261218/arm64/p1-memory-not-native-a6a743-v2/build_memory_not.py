#!/usr/bin/env python3
"""Exact AArch64 MMU test input closure; no physical device or guest operation."""
from pathlib import Path
import hashlib,json,os,shlex,subprocess,time

OUT=Path(__file__).resolve().parent
BASE=OUT.parent
DONOR=BASE/'p1-gpu-runner-20261218-v3/source'
OLD=BASE.parent/'skrillex'
SOURCE=OUT/'source'
CC=Path('/usr/bin/aarch64-linux-gnu-gcc')
QEMU=Path('/usr/bin/qemu-aarch64')
RESULT={'schema':'p1-memory-not-native-closure-v1','started_unix':time.time(),'commands':[],
        'physical_execution':False,'guest_kernel_or_library_modified':False,
        'claim':'Complete AArch64 system-MMU regression under qemu-aarch64 Cortex-A57; exact target compilation inputs, not an exact target checkout.'}
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def git(p,*a):return subprocess.check_output(['git','-C',str(p),*a],text=True).strip()
def state(p):return {'head':git(p,'rev-parse','HEAD'),'tree':git(p,'rev-parse','HEAD^{tree}'),'status':git(p,'status','--porcelain')}
def run(name,args,cwd=SOURCE,env=None,timeout=180):
    start=time.monotonic();args=[str(x) for x in args]
    r=subprocess.run(args,cwd=cwd,env=env,capture_output=True,timeout=timeout)
    a=OUT/(name+'.stdout');b=OUT/(name+'.stderr');a.write_bytes(r.stdout);b.write_bytes(r.stderr)
    RESULT['commands'].append({'name':name,'argv':args,'exit_code':r.returncode,'seconds':time.monotonic()-start,'stdout_sha256':sha(a),'stderr_sha256':sha(b)})
    assert r.returncode==0,(name,r.returncode,r.stderr.decode(errors='replace')[-2000:])
    return r
before=None;donor_before=None
try:
    assert not (OUT/'native-result.json').exists(),'preserve prior attempt'
    manifest=json.loads((OUT/'closure-manifest.json').read_text())
    assert manifest['target_commit']=='3064ba3c292bec20dceec5d7f9ea90e1c4038067'
    assert manifest['target_tree']=='6a7bfaead905fd9a577123604d617513dada64e8'
    assert sha(OUT/'closure.patch')==manifest['patch_sha256']
    before=state(OLD);donor_before=state(DONOR)
    assert donor_before=={'head':manifest['donor_commit'],'tree':manifest['donor_tree'],'status':''}
    RESULT['target_commit']=manifest['target_commit'];RESULT['target_tree']=manifest['target_tree'];RESULT['donor_before']=donor_before
    RESULT['closure_manifest']=manifest
    run('clone',['git','clone','--shared','--no-checkout',DONOR,SOURCE],OUT)
    run('checkout',['git','checkout','--detach',manifest['donor_commit']])
    run('apply',['git','apply','--check',OUT/'closure.patch'])
    run('apply-exact-inputs',['git','apply',OUT/'closure.patch'])
    for name,digest in manifest['files'].items():assert sha(SOURCE/name)==digest,name
    RESULT['build_checkout']=state(SOURCE)
    assert RESULT['build_checkout']['head']==manifest['donor_commit']
    assert sha(CC)=='50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603'
    RESULT['compiler']={'path':str(CC),'sha256':sha(CC),'identity':run('compiler-identity',[CC,'--version']).stdout.decode()}
    RESULT['qemu']={'path':str(QEMU),'sha256':sha(QEMU),'identity':run('qemu-identity',[QEMU,'--version']).stdout.decode()}
    RESULT['libc_a_sha256']=sha('/usr/aarch64-linux-gnu/lib/libc.a')
    env=os.environ.copy()
    for name in ['CFLAGS','CPPFLAGS','LDFLAGS','CC','MAKEFLAGS','MFLAGS','LD_PRELOAD']:env.pop(name,None)
    target='build/aarch64/x64-system-mmu-controls'
    dry=run('make-dry',['make','-Bn',target,'CROSS_CC='+str(CC)],env=env).stdout.decode()
    actual=shlex.split(next(line for line in dry.splitlines() if line.startswith(str(CC)+' ')))
    expected=list(manifest['compile_argv']);expected[0]=str(CC)
    assert actual==expected,(actual,expected)
    dependency_args=actual[:actual.index('-o')]+['-MM']
    dependency=run('dependencies',dependency_args,env=env).stdout.decode()
    names=set()
    for line in dependency.replace('\\\n',' ').splitlines():
        if line.strip():names.update(os.path.normpath(name) for name in shlex.split(line.split(':',1)[1]))
    for name in names:
        assert name in manifest['files'],('unqualified dependency',name)
        assert sha(SOURCE/name)==manifest['files'][name],name
    assert set(manifest['units']).issubset(names)
    RESULT['actual_dependency_closure']={name:sha(SOURCE/name) for name in sorted(names)}
    run('build',['make',target,'CROSS_CC='+str(CC)],env=env)
    binary=SOURCE/target
    RESULT['binary']={'path':str(binary),'bytes':binary.stat().st_size,'sha256':sha(binary)}
    run('readelf',['aarch64-linux-gnu-readelf','-h','-l',binary])
    test=run('test',[QEMU,'-cpu','cortex-a57',binary],env=env)
    assert b'OpenSSL NOT dword/qword RAM' in test.stdout
    assert b'native AArch64' in test.stdout or b'AArch64' in test.stdout
    RESULT['test_stdout']=test.stdout.decode()
    for name,digest in manifest['files'].items():assert sha(SOURCE/name)==digest,name
    RESULT['status']='PASS'
except BaseException as e:
    RESULT['status']='FAIL';RESULT['error']=repr(e)
    raise
finally:
    if before is not None:
        RESULT['original_unchanged']=state(OLD)==before
        RESULT['donor_unchanged']=state(DONOR)==donor_before
        if not RESULT['original_unchanged'] or not RESULT['donor_unchanged']:RESULT['status']='FAIL'
    RESULT['finished_unix']=time.time()
    (OUT/'native-result.json').write_text(json.dumps(RESULT,indent=2)+'\n')
    print(json.dumps({k:RESULT[k] for k in ['status','target_commit','target_tree','binary','error','original_unchanged','donor_unchanged'] if k in RESULT}))
