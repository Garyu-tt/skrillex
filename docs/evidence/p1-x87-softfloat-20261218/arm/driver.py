#!/usr/bin/env python3
"""Extract an authenticated source closure into an empty, owned directory."""
import base64,contextlib,hashlib,io,json,pathlib,resource,subprocess,sys,tarfile,time,traceback
D=pathlib.Path(__file__).resolve().parent
EXPECTED='0d5c56e118b4394959dbb7b41672b8b5422072aaa597000287640b4f5a946c30'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))

def require(ok,detail):
    if not ok: raise RuntimeError(detail)

def sha(b): return hashlib.sha256(b).hexdigest()

def main():
    start=time.monotonic()
    content=base64.b64decode((D/'payload.b64').read_bytes(),validate=True)
    require(sha(content)==EXPECTED,'payload digest')
    require(not (D/'source').exists(),'source destination exists')
    with tarfile.open(fileobj=io.BytesIO(content),mode='r:gz') as archive:
        members=archive.getmembers(); names=set()
        for m in members:
            path=pathlib.PurePosixPath(m.name)
            require(m.isfile() and m.size<500000,'tar member type/size')
            require(not path.is_absolute() and '..' not in path.parts and str(path)==m.name,'tar member path')
            require(m.name not in names,'duplicate member'); names.add(m.name)
            require(m.name in ('source-freeze.json','qualify.py') or m.name.startswith('source/'),'unexpected path')
        freeze=json.loads(archive.extractfile('source-freeze.json').read())
        require(names=={'source-freeze.json','qualify.py'}|{'source/'+name for name in freeze['files']},'complete source inventory')
        for m in members:
            data=archive.extractfile(m).read(); destination=D/m.name
            if m.name.startswith('source/'):
                require(sha(data)==freeze['files'][m.name[7:]],'source digest '+m.name)
            destination.parent.mkdir(parents=True,exist_ok=True)
            with destination.open('xb') as f: f.write(data)
    (D/'prepared.json').write_text(json.dumps({'archive_sha256':EXPECTED,
        'candidate_commit':freeze['candidate_commit'],'candidate_tree':freeze['candidate_tree'],
        'source_sha256':freeze['files'],'donor_used':False,'physical_execution':False},indent=2)+'\n')
    argv=[sys.executable,'-B',str(D/'qualify.py'),str(D/'source'),str(D/'qualification-01'),'arm',str(D/'source-freeze.json')]
    with (D/'validation.stdout').open('xb') as out,(D/'validation.stderr').open('xb') as err:
        result=subprocess.run(argv,stdout=out,stderr=err,timeout=600)
    receipt={'schema':'x87-softfloat-wsl-driver-v1','argv':argv,'exit_code':result.returncode,
        'elapsed_seconds':time.monotonic()-start,'candidate_commit':freeze['candidate_commit'],
        'archive_sha256':EXPECTED,'donor_used':False,'physical_execution':False}
    (D/'driver-result.json').write_text(json.dumps(receipt,indent=2)+'\n');print(json.dumps(receipt),flush=True)
    return result.returncode

with (D/'driver.stdout').open('x') as out,(D/'driver.stderr').open('x') as err,contextlib.redirect_stdout(out),contextlib.redirect_stderr(err):
    try: status=main()
    except BaseException as e:
        traceback.print_exc();(D/'driver-error.json').write_text(json.dumps({'error':repr(e),'physical_execution':False})+'\n');status=1
sys.exit(status)
