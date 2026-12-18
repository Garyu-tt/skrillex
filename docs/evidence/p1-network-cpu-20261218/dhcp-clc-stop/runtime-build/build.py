#!/usr/bin/env python3
import base64,datetime,hashlib,json,os,pathlib,subprocess,time
B=pathlib.Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492')
P=B/'p1-net-user-a6a743'
D=pathlib.Path('/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps')
R=pathlib.Path('/home/mirbi/projects/noosphere-novm-r02/runtime')
source=P/'source'
receipt={'start_utc':datetime.datetime.now(datetime.timezone.utc).isoformat(),'source_commit':'94b39f59bd2e4036a76dbc427a3aa8ed890d46a5','steps':[],'physical_execution':False}
def step(args,cwd=None,env=None):
    n=len(receipt['steps']);start=time.monotonic()
    run=subprocess.run(args,cwd=cwd,env=env,capture_output=True)
    (P/f'step-{n:02d}.stdout').write_bytes(run.stdout);(P/f'step-{n:02d}.stderr').write_bytes(run.stderr)
    receipt['steps'].append({'command':args,'cwd':str(cwd) if cwd else None,'exit_code':run.returncode,'seconds':time.monotonic()-start})
    (P/'build.json').write_text(json.dumps(receipt,indent=2)+'\n')
    if run.returncode:raise RuntimeError('step failed '+str(n))
    return run.stdout.decode()
try:
    bundle=base64.b64decode((P/'source.bundle.b64').read_text(),validate=True)
    assert hashlib.sha256(bundle).hexdigest()=='00dbbb8799b0777bdab8efd851e353c353679c351794792af25f16a71d054d14'
    with (P/'source.bundle').open('xb') as f:f.write(bundle)
    step(['git','clone','--no-hardlinks','--no-checkout',str(B/'p1-alpine-movaps-a6a743/source-r2'),str(source)])
    step(['git','fetch',str(P/'source.bundle'),'HEAD'],source)
    step(['git','checkout','--detach',receipt['source_commit']],source)
    receipt['source_tree']=step(['git','rev-parse','HEAD^{tree}'],source).strip()
    assert not step(['git','status','--porcelain'],source).strip()
    runtime=R/'usr/lib/x86_64-linux-gnu'
    library=runtime/'libslirp.so.0.4.0'
    assert hashlib.sha256(library.read_bytes()).hexdigest()=='12ee83fb069a5be30b9e450f69a5e07eec4861f2e9b574c46a4052f086c341f3'
    env=dict(os.environ,LD_LIBRARY_PATH=':'.join(map(str,[runtime,R.parent/'compat',D/'usr/lib/x86_64-linux-gnu',D/'lib/x86_64-linux-gnu'])))
    args=['make','-j2','CC='+str(B/'p0-tiny-linux-6.12.117/bin/cc'),'SLIRP_CFLAGS=-I/srv/mirbi/memory/projects/p1-a6a743/net-user-deps-01/root/usr/include/slirp','SLIRP_LIBS='+str(library),'LDFLAGS=-Wl,-rpath-link,'+str(runtime),'check-net-user']
    receipt['build_environment']={'LD_LIBRARY_PATH':env['LD_LIBRARY_PATH']}
    step(args,source,env)
    step(['python3','-B','tests/linux_replay_cli.py','build/ld16-reference'],source,env)
    receipt['artifacts']=[]
    for name in ('build/ld16-reference-net-user','build/ld16-reference','build/replay-net','build/replay-service'):
        p=source/name
        receipt['artifacts'].append({'path':str(p),'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()})
    assert not step(['git','status','--porcelain'],source).strip()
    receipt['status']='BUILD_AND_CONTRACT_TESTS_PASS'
except Exception as exc:
    receipt['status']='FAILED';receipt['error']=repr(exc)
finally:
    receipt['end_utc']=datetime.datetime.now(datetime.timezone.utc).isoformat()
    (P/'build.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print(json.dumps(receipt),flush=True)
